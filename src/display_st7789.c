#include <appotech/display.h>
#include <appotech/soc.h>
#include <appotech/gpio.h>
#include <appotech/power.h>
#include "board.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Evidence: research/silvergear/display-probe.md and research/display.md. These are custom SPR numbers, not MMIO. */
#define LCD_CONTROL 0xa800u
#define LCD_STATUS 0xa804u
#define LCD_PIO 0xa858u
/* Silvergear stock panel resource at SPI 0xa7000, command table 0xa7288.
 * Same JT5295 LCD/compositor engine; ST7789V byte commands and address windows. */
struct panel_step { uint32_t operation,value; };
static const struct panel_step panel_init[] = {
#include "panel.inc"
};
static enum apx_display_state state;
static unsigned init_phase,init_index,window_index;
static uint32_t deadline,pixel_count,timeout_count;
static const uint16_t *source;
static unsigned rect_w,rect_h,row,column,stride;
static uint16_t fill_color;
static int filling;
static enum apx_display_rotation rotation=APX_LCD_DEFAULT_ROTATION;
static unsigned rect_x,rect_y,strip_height,strip_converted;
static unsigned dma,dma_active;
static uint32_t dma_count,transfer_start,last_transfer_ticks;
static const uint8_t *luma,*chroma;
static unsigned dma_pitch,dma_rows,conversion_row;
/* Two-row conversion, bounded strips; no workspace growth for 320x240. */
static uint8_t dma_frame[65536] __attribute__((section(".display_dma"),aligned(32)));
#include "display_rgb_table.inc"

#ifdef APX_LCD_TE_SYNC
/* Tearing-effect synchronisation (vision-211646). Read from that camera's stock firmware (flash dump, RAM addresses):
 *  - the panel table enables the TE output (35 00) and byte 39 of the panel record (the structure at flash 0x7e638, so 0x7e65f) is 1;
 *  - for that value the stock set-up 0x02034d68..0x02034d94 registers 0x02033a60 as the handler of LCD event 4, sets a804 bit 20
 *    (0x020303d8(20,1)) and a800 bit 5 with bits 6 and 7 clear (0x02030758(0,1)); its control word is then 0x31, where this driver has 0x11;
 *  - the LCD interrupt routine 0x020307d8 calls that handler when a804 has bits 4 and 20, after writing bit 12 to acknowledge;
 *  - the handler sets a800 bit 1, the frame trigger (0x020307a0), when 0x0202e290 returns non-zero and the byte at RAM 0x0208137c is 0
 *    (taken to mean: a frame is ready to go; not established).
 * So the stock firmware starts every frame transfer at event 4, which is taken here to be the TE edge on PE3 (bus_init already
 * makes PE3 the controller's input, as the stock 0x020309f8 does). Here the event is polled, not served by an interrupt: CPU
 * interrupt 4 stays masked. Not established: which TE edge raises the event, and what bits 5 and 6 of a800 do by themselves. */
#ifndef APX_LCD_TE_TIMEOUT_TICKS
#define APX_LCD_TE_TIMEOUT_TICKS 1311u /* 40 ms: more than two refreshes of a 60 Hz panel */
#endif
static struct apx_display_te_info te;
static unsigned te_misses;
/* Wait for the next TE event. Returns 0 with *at set to its time, -1 after the timeout. */
static __attribute__((noinline)) int te_event(uint32_t *at) {
    const uint32_t until=apx_ticks()+APX_LCD_TE_TIMEOUT_TICKS;
    apx_spr_write(LCD_STATUS,0x00901000u); /* acknowledge an old event (bit 12); event 4 enabled (bit 20), the other sources off */
    for(unsigned i=1;;++i) {
        if(apx_spr_read(LCD_STATUS)&0x10u) { *at=apx_ticks();return 0; }
        if(!(i&255u)) {
            if(apx_deadline_expired(until))return -1;
            apx_maintenance();
        }
    }
}
/* The trigger without TE, bit 5 off again (the compositor was already started). Its own function: constant targets in the listing. */
static __attribute__((noinline)) void te_missed_trigger(void) {
    apx_spr_write(LCD_CONTROL,0x11);apx_spr_write(LCD_CONTROL,0x13);
}
/* Start the frame that dma_start has set up: at the next TE event, or unsynchronised when none comes.
 * A function of its own (like te_event) so that every register write in it has a constant target in the listing. */
static __attribute__((noinline)) void te_start(void) {
    uint32_t at;
    const uint32_t from=apx_ticks();
    apx_spr_write(LCD_CONTROL,0x31);apx_spr_write(0xc800,3);
    if(!te_event(&at)) {
        apx_spr_write(LCD_CONTROL,0x33); /* the stock handler's trigger, 0x020307a0 */
        ++te.synced;te_misses=0;
        te.last_wait_ticks=at-from;
        if(te.last_wait_ticks>te.max_wait_ticks)te.max_wait_ticks=te.last_wait_ticks;
    } else {
        /* No event: the unsynchronised start, with bit 5 off again. */
        te_missed_trigger();
        ++te.timeouts;
        if(++te_misses>=3)te.enabled=0;
    }
}
int apx_display_set_te_sync(int enabled) {
    if(!enabled) { te.enabled=0;return 0; }
    if(state!=APX_DISPLAY_READY)return -1;
    uint32_t first=0,last=0;
    unsigned events=0;
    te.period_ticks=0;te_misses=0;
    apx_spr_write(LCD_CONTROL,0x31);
    for(unsigned i=0;i<5;++i)
        if(!te_event(&last)) { if(!events++)first=last; }
        else { events=0;break; }
    if(events==5)te.period_ticks=(last-first)/4u;
    apx_spr_write(LCD_STATUS,0x00801000u);
    apx_spr_write(LCD_CONTROL,0x11);
    te.enabled=1;return 0;
}
void apx_display_get_te_info(struct apx_display_te_info *info) { *info=te; }
/* The unsynchronised start, and the control word restored after a frame. Functions of their own, like te_start, so that their
 * register writes have constant targets in the listing. */
static __attribute__((noinline)) void plain_start(void) {
    apx_spr_write(LCD_CONTROL,0x11);apx_spr_write(0xc800,3);
    apx_spr_write(LCD_CONTROL,0x13);
}
static __attribute__((noinline)) void te_frame_done(void) {
    if(apx_spr_read(LCD_CONTROL)&0x20u)apx_spr_write(LCD_CONTROL,0x11); /* bit 5 off, trigger off: as bus_init leaves it */
}
#else
int apx_display_set_te_sync(int enabled) { return enabled?-1:0; }
void apx_display_get_te_info(struct apx_display_te_info *info) { memset(info,0,sizeof(*info)); }
#endif

static void update(uint32_t spr,uint32_t mask,uint32_t bits) {
    apx_spr_write(spr,(apx_spr_read(spr)&~mask)|bits);
}
static void gpio_write(unsigned group,unsigned mask,int high) {
    apx_gpio_write(group,mask,high?mask:0);
}
static void bus_pin_group(unsigned group,unsigned mask) {
    update(0x8380u+4u*group,mask,mask);
    update(0x8040u+4u*group,mask,0);
    update(0x8100u+4u*group,mask,mask);
}
static void settle(void) {
    /* Match stock command helper's 200-iteration settling loop.
     * Timing is conservative and depends on the inherited CPU clock. */
    for(unsigned i=0;i<200;++i)apx_cpu_relax();
}
static void panel_reset(int high) {
    /* Stock 02002ef8 -> 02034d2c -> 0202c654: dedicated reset output,
     * selector 2 in 886c[29:27]; this is not PB1 GPIO. */
    if(high) {
        update(0x886c,0x38000403u,0x10000403u);
        update(0x8874,0x100,0);
    } else {
        update(0x886c,0x400,0);update(0x8874,0x100,0x100);
    }
}
/* The panel keeps its memory over a reset: lit before the first picture, it would show the one of the program before.
 * `drawn`: a transfer has completed since apx_display_init. `light_wanted`: what the program asked for; on, unless it says otherwise. */
static uint8_t drawn,light_wanted;
static void light(int enabled) {
    if(state!=APX_DISPLAY_OFF && apx_power_update(0x54,0x40,enabled?0x40:0))
        state=APX_DISPLAY_ERROR;
}
void apx_display_backlight(int enabled) {
    light_wanted=enabled!=0;
    if(drawn || !enabled)light(enabled);
}
static void transfer_done(void) {
    source=NULL;state=APX_DISPLAY_READY;last_transfer_ticks=apx_ticks()-transfer_start;
    if(!drawn) { drawn=1;if(light_wanted)light(1); }
}
void apx_display_shutdown(void) {
    if(state==APX_DISPLAY_OFF)return;
    /* Let a transfer in flight finish (a frame is ~60 ms) before the compositor and LCD are switched off under it: a BootROM
     * hand-back requested over USB while an SDL present waited on the DMA left the camera off the bus. Bounded at 100 ms. */
    for(uint32_t until=apx_ticks()+3277;state==APX_DISPLAY_BUSY&&!apx_deadline_expired(until);)apx_display_poll();
    light(0);
    apx_spr_write(LCD_CONTROL,0);
    apx_spr_write(0xc800,0);
    apx_spr_write(0xc818,0);
    apx_spr_write(0xc828,0);apx_spr_write(0xc830,0);
    update(0x4800,(1u<<4)|(1u<<21),0);
    update(LCD_STATUS,0x001f0000u,0);
    apx_spr_write(0xa85c,0);apx_spr_write(0xa86c,0);
    source=NULL;dma_active=0;state=APX_DISPLAY_OFF;
}
static int byte_out(unsigned value) {
    uint32_t until=apx_ticks()+APX_LCD_PIO_TIMEOUT_TICKS;
    apx_spr_write(LCD_PIO,value&255u);
    while(!(apx_spr_read(LCD_STATUS)&0x80000000u)) {
        if(apx_deadline_expired(until)) {
            ++timeout_count;apx_display_shutdown();state=APX_DISPLAY_ERROR;
            return -1;
        }
        apx_maintenance();
    }
    return 0;
}
static int panel_byte(unsigned value,int data) {
    gpio_write(APX_LCD_RS_GROUP,APX_LCD_RS_MASK,data);settle();
    return byte_out(value);
}
static void wait_ms(unsigned ms) { deadline=apx_ticks()+(ms*32768u+999u)/1000u; }
void apx_display_init(void) {
    /* Stop inherited display DMA before configuring pins or touching GRAM.
     * Keep CPU display interrupts masked: this driver polls exclusively. */
    apx_spr_write(LCD_CONTROL,0);
    apx_spr_write(0xc800,0);
    apx_spr_write(0xc818,0);
    apx_spr_write(0xc828,0);apx_spr_write(0xc830,0);
    update(0x4800,(1u<<4)|(1u<<21),0);
    update(0x8840,1u<<25,0); /* active-low LCD clock gate */
    update(0x8840,1u<<7,0); /* compositor clock, vendor 0x02029e18 */
    state=APX_DISPLAY_INITIALIZING;source=NULL;
    init_phase=init_index=0;pixel_count=timeout_count=dma_count=last_transfer_ticks=0;
    dma=dma_active=0;
    drawn=0;light_wanted=1;light(0);
    panel_reset(1);
    wait_ms(50);
}
static void bus_init(void) {
    /* Silvergear 0x0203269c: pinmux selector 16 = LCD (13). Preserve unrelated pins. */
    update(0x8348,0x3c0,13u<<6);
    bus_pin_group(2,0x1fe0);bus_pin_group(4,0x16);
    update(0x8380+4*4,8,8);update(0x8040+4*4,8,8);update(0x8100+4*4,8,8);
    apx_spr_write(LCD_STATUS,0x00809f00); /* stock status clear/config; IRQ sources off */
    apx_spr_write(0xa808,6);
    apx_spr_write(0xa80c,0x44);
    apx_spr_write(0xa810,0x090000ff);
    apx_spr_write(0x887c,(APX_LCD_CLOCK_DIVIDER-1u)<<2);
    for(unsigned spr=0xa814;spr<=0xa838;spr+=4)apx_spr_write(spr,0);
    apx_spr_write(0xa840,APX_DISPLAY_NATIVE_WIDTH);apx_spr_write(0xa844,APX_DISPLAY_NATIVE_HEIGHT);
    apx_spr_write(0xa848,APX_DISPLAY_NATIVE_WIDTH-1);apx_spr_write(0xa84c,APX_DISPLAY_NATIVE_HEIGHT-1);
    apx_spr_write(0xa854,0);
    for(unsigned spr=0xa85c;spr<=0xa86c;spr+=4)apx_spr_write(spr,0);
    /* Own the full compositor path: no inherited frame, IRQ, overlay or LUT.
     * Identity scaler coefficients from stock 0x0205dc4c (40 words). */
    static const uint32_t coefficients[40]={
        0x40000000,0,0x40000000,0,0x40000000,0,0x40000000,0,
        0x40000000,0,0x40000000,0,0x40000000,0,0x40000000,0,
        0x4000,0xff083efb,0xfc123af8,0xfa1e31f7,0xf82729f8,
        0xf7311efa,0xf83a12fc,0xfb3e08ff,
        0x40000000,0,0x40000000,0,0x40000000,0,0x40000000,0,
        0x40000000,0,0x40000000,0,0x40000000,0,0x40000000,0};
    apx_spr_write(0xc804,15);apx_spr_write(0xc808,0);apx_spr_write(0xc80c,0);
    apx_spr_write(0xc814,0);apx_spr_write(0xc81c,0x707);
    apx_spr_write(0xc824,0);apx_spr_write(0xc838,0x4000);
    for(unsigned spr=0xc83c;spr<=0xc878;spr+=4)apx_spr_write(spr,0);
    for(unsigned i=0;i<40;++i)apx_spr_write(0xc880+4*i,coefficients[i]);
    apx_spr_write(LCD_CONTROL,0x11); /* MCU bus, enabled; no DMA frame trigger */
}
enum apx_display_state apx_display_status(void) { return state; }
uint32_t apx_display_pixels_sent(void) { return pixel_count; }
uint32_t apx_display_timeouts(void) { return timeout_count; }
uint32_t apx_display_dma_transfers(void) { return dma_count; }
uint32_t apx_display_last_transfer_ticks(void) { return last_transfer_ticks; }
int apx_display_set_rotation(enum apx_display_rotation value) {
    if((unsigned)value>APX_DISPLAY_ROTATE_270 || state==APX_DISPLAY_BUSY || state==APX_DISPLAY_INITIALIZING)return -1;
    rotation=value;return 0;
}
enum apx_display_rotation apx_display_get_rotation(void) { return rotation; }
unsigned apx_display_width(void) { return rotation&1?APX_DISPLAY_NATIVE_HEIGHT:APX_DISPLAY_NATIVE_WIDTH; }
unsigned apx_display_height(void) { return rotation&1?APX_DISPLAY_NATIVE_WIDTH:APX_DISPLAY_NATIVE_HEIGHT; }
static int queue(unsigned x,unsigned y,unsigned w,unsigned h) {
    unsigned screen_w=apx_display_width(),screen_h=apx_display_height();
    if(state!=APX_DISPLAY_READY || !w || !h || x>=screen_w || y>=screen_h ||
       w>screen_w-x || h>screen_h-y)return -1;
    rect_w=w;rect_h=h;row=column=window_index=0;
    rect_x=x;rect_y=y;strip_height=strip_converted=0;
    /* MADCTL traversal makes row-major logical pixels contiguous at every rotation.
     * Stock initialization uses 0x00 in portrait. Optical mounting is checked live. */
    static const uint8_t madctl[]={0x00,0x60,0xc0,0xa0};
    uint8_t values[]={0x36,madctl[rotation],0x2a,x>>8,x,(x+w-1)>>8,x+w-1,
                      0x2b,y>>8,y,(y+h-1)>>8,y+h-1,0x2c};
    /* Send the window as one bounded sequence; no state changes until validation above. */
    for(unsigned i=0;i<sizeof(values);++i)
        if(panel_byte(values[i],i!=0&&i!=2&&i!=7&&i!=12)<0)return -1;
    gpio_write(APX_LCD_RS_GROUP,APX_LCD_RS_MASK,1);settle();
    window_index=1;
    dma=dma_active=conversion_row=0;transfer_start=apx_ticks();state=APX_DISPLAY_BUSY;return 0;
}
int apx_display_blit(unsigned x,unsigned y,unsigned w,unsigned h,const uint16_t *pixels,unsigned pitch) {
    uint64_t words=h?(uint64_t)(h-1)*pitch+w:0;
    if(!pixels || ((uintptr_t)pixels&1) || pitch<w || words>SIZE_MAX/sizeof(*pixels) ||
       words*sizeof(*pixels)>UINTPTR_MAX-(uintptr_t)pixels)return -1;
    if(queue(x,y,w,h)<0)return -1;
    source=pixels;stride=pitch;filling=0;return 0;
}
int apx_display_blit_dma(unsigned x,unsigned y,unsigned w,unsigned h,const uint16_t *pixels) {
    uintptr_t address=(uintptr_t)pixels;
    uint64_t bytes=(uint64_t)w*h*2;
    if(address&1 || !bytes || (w|h)&1 || address<APX_RAM_BASE || address>=APX_RAM_END ||
       bytes>APX_RAM_END-address)return -1;
    /* The source must not overlap the conversion workspace itself (0x02210000 in the split layout; elsewhere in LAYOUT=large). */
    if(address<(uintptr_t)&dma_frame+sizeof(dma_frame) && address+bytes>(uintptr_t)&dma_frame)return -1;
    if(queue(x,y,w,h)<0)return -1;
    source=pixels;stride=w;filling=0;dma=1;return 0;
}
static int ddr_range(const void *p,uint64_t bytes) {
    uintptr_t a=(uintptr_t)p;
    return !(a&31) && a>=APX_RAM_BASE && a<APX_RAM_END && bytes<=APX_RAM_END-a;
}
int apx_display_blit_nv21(unsigned x,unsigned y,unsigned w,unsigned h,
                         const uint8_t *y_plane,const uint8_t *vu_plane,unsigned pitch) {
    if(!w || !h || (w|h)&1 || pitch<w || pitch&31 ||
       !ddr_range(y_plane,(uint64_t)pitch*h) ||
       !ddr_range(vu_plane,(uint64_t)pitch*(h/2)))return -1;
    if(queue(x,y,w,h)<0)return -1;
    luma=y_plane;chroma=vu_plane;dma_pitch=pitch;dma_rows=h;dma=2;return 0;
}
static uint8_t clamp_chroma(int value) {
    return value<0?0:value>255?255:value;
}
static void convert_strip(void) {
    dma_pitch=(rect_w+31)&~31u;
    if(!strip_height) {
        strip_height=(sizeof(dma_frame)/dma_pitch*2/3)&~1u;
        if(strip_height>rect_h-row)strip_height=rect_h-row;
        strip_converted=0;
    }
    dma_rows=strip_height;
    const uint16_t *first=source+(row+strip_converted)*stride,*second=first+stride;
    uint8_t *y_out=dma_frame+strip_converted*dma_pitch;
    uint8_t *vu_out=dma_frame+strip_height*dma_pitch+(strip_converted/2)*dma_pitch;
    memset(y_out,0,dma_pitch*2);memset(vu_out,128,dma_pitch);
    for(unsigned x=0;x<rect_w;x+=2) {
        int u=0,v=0;
        for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx) {
            unsigned pixel=(dy?second:first)[x+dx];
            const struct rgb_component *r=&rgb_red[pixel>>11];
            const struct rgb_component *g=&rgb_green[(pixel>>5)&63];
            const struct rgb_component *b=&rgb_blue[pixel&31];
            y_out[dy*dma_pitch+x+dx]=(r->y+g->y+b->y)>>8;
            u+=r->u+g->u+b->u;v+=r->v+g->v+b->v;
        }
        /* Full-range BT.601; this board consumes V,U, not U,V. */
        vu_out[x]=clamp_chroma(128+(v>>10));
        vu_out[x+1]=clamp_chroma(128+(u>>10));
    }
    strip_converted+=2;luma=dma_frame;chroma=dma_frame+dma_pitch*strip_height;
}
static void dma_start(void) {
    unsigned geometry=((dma_rows-1)<<16)|(rect_w-1);
    apx_spr_write(LCD_CONTROL,0);apx_spr_write(0xc800,0);
    apx_spr_write(LCD_STATUS,0x00809f00);apx_spr_write(0xc80c,0);
    apx_spr_write(0xc810,geometry);apx_spr_write(0xc820,geometry);
    apx_spr_write(0xc828,(uintptr_t)luma);apx_spr_write(0xc830,(uintptr_t)chroma);
    apx_spr_write(0xc82c,dma_pitch/4);apx_spr_write(0xc834,dma_pitch/4);
    apx_spr_write(0xc920,65536);apx_spr_write(0xc924,65536);
    apx_spr_write(0xc928,geometry);apx_spr_write(0xc92c,geometry);
    /* RGB565 output, YUV conversion, identity scaler, main plane only. */
    apx_spr_write(0xc818,0x52081);
    apx_spr_write(0xa840,rect_w);apx_spr_write(0xa844,dma_rows);
    apx_spr_write(0xa848,rect_w-1);apx_spr_write(0xa84c,dma_rows-1);
    apx_spr_write(0xa854,rect_w*dma_rows*2-1);
    /* LCD packing words from panel config; these are not RAM pointers. */
    apx_spr_write(0xa85c,0x02100008);apx_spr_write(0xa868,0);apx_spr_write(0xa86c,0);
#ifdef APX_LCD_TE_SYNC
    if(te.enabled)te_start();
    else plain_start();
#else
    apx_spr_write(LCD_CONTROL,0x11);apx_spr_write(0xc800,3);
    apx_spr_write(LCD_CONTROL,0x13);
#endif
    deadline=apx_ticks()+32768;dma_active=1;++dma_count;
}
int apx_display_fill(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t color) {
    if(queue(x,y,w,h)<0)return -1;
    fill_color=color;filling=1;source=NULL;return 0;
}
void apx_display_poll(void) {
    if(state==APX_DISPLAY_INITIALIZING) {
        if(!apx_deadline_expired(deadline))return;
        if(init_phase==0) { panel_reset(0);wait_ms(100);++init_phase; }
        else if(init_phase==1) { panel_reset(1);wait_ms(50);++init_phase; }
        else if(init_phase==2) { bus_init();wait_ms(20);++init_phase; }
        else if(init_index<sizeof(panel_init)/sizeof(panel_init[0])) {
            const struct panel_step *s=&panel_init[init_index++];
            if(s->operation!=3 && panel_byte(s->value,s->operation==1)<0)return;
            wait_ms(s->operation==3?s->value:0);
        } else { state=APX_DISPLAY_READY; }
        return;
    }
    if(state!=APX_DISPLAY_BUSY)return;
    if(dma) {
        if(!dma_active) {
            if(dma==1 && !strip_height){convert_strip();return;}
            if(dma==1 && strip_converted<strip_height) { convert_strip();return; }
            if(apx_dma_clean(luma,dma_pitch*dma_rows)<0 ||
               apx_dma_clean(chroma,dma_pitch*(dma_rows/2))<0) {
                apx_display_shutdown();state=APX_DISPLAY_ERROR;return;
            }
            dma_start();
        } else {
            uint32_t status=apx_spr_read(LCD_STATUS);
            if((status&0x80000008u)==0x80000008u && (apx_spr_read(0xc80c)&1)) {
                apx_spr_write(0xc800,0);apx_spr_write(0xc818,0);
                apx_spr_write(0xc828,0);apx_spr_write(0xc830,0);
                apx_spr_write(0xc80c,0);
                apx_spr_write(LCD_STATUS,0x00800800);
#ifdef APX_LCD_TE_SYNC
                te_frame_done(); /* the panel commands of the next frame go out with bit 5 off */
#endif
                pixel_count+=rect_w*dma_rows;row+=dma_rows;dma_active=0;strip_height=strip_converted=0;
                if(row==rect_h)transfer_done();
            } else if(apx_deadline_expired(deadline)) {
                ++timeout_count;apx_display_shutdown();state=APX_DISPLAY_ERROR;
            }
        }
        return;
    }
    /* Bounded bursts keep EP0, bulk debugging, ticks and recovery responsive. */
    for(unsigned budget=0;budget<16;++budget) {
        uint16_t pixel=filling?fill_color:source[row*stride+column];
        if(byte_out(pixel>>8)<0 || byte_out(pixel)<0)return;
        ++pixel_count;
        if(++column==rect_w) {
            column=0;
            if(++row==rect_h) { transfer_done();return; }
        }
    }
}
