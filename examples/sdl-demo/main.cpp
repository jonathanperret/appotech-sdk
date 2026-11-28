// SDL3 on the JT5295: the software renderer on the camera panel through sdl/src (video driver) and sdl/bsp (board layer).
// Exercises what Scratch Everywhere's SDL3 renderer relies on: SDL_RenderGeometry, a render-target texture (its pen layer), rotated and
// alpha-modulated textures, SDL_RenderReadPixels, keyboard input. Without input the sprite moves on its own.
// Arrows (the d-pad) steer, A (Shutter) changes the pen colour, holding Power quits (SDL_EVENT_QUIT).
// An optional 0:/sdl-demo/sprite.bmp replaces the generated sprite. The log reports frame rate, heap use and a frame checksum.
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <appotech/debug.h>
#include <appotech/usb.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

extern "C" void *sbrk(intptr_t);
extern "C" unsigned char __heap_start[];

namespace {
struct SdlDeleter {
    void operator()(SDL_Texture *t) const { SDL_DestroyTexture(t); }
    void operator()(SDL_Surface *s) const { SDL_DestroySurface(s); }
};
using Texture = std::unique_ptr<SDL_Texture, SdlDeleter>;
using Surface = std::unique_ptr<SDL_Surface, SdlDeleter>;

unsigned long heap_used() { return static_cast<unsigned long>(static_cast<unsigned char *>(sbrk(0)) - __heap_start); }

Surface make_sprite() {
    if (SDL_Surface *bmp = SDL_LoadBMP("0:/sdl-demo/sprite.bmp")) {
        SDL_Log("sdl-demo: sprite from SD, %dx%d", bmp->w, bmp->h);
        return Surface(bmp);
    }
    Surface s(SDL_CreateSurface(24, 24, SDL_PIXELFORMAT_ARGB8888));
    for (int y = 0; y < 24; ++y)
        for (int x = 0; x < 24; ++x) {
            float dx = x - 11.5f, dy = y - 11.5f, r = std::sqrt(dx * dx + dy * dy);
            Uint8 alpha = r < 11.f ? 255 : 0;
            Uint8 shade = static_cast<Uint8>(255 - r * 12);
            SDL_WriteSurfacePixel(s.get(), x, y, x < 12 ? 255 : shade, shade, y < 12 ? 255 : 64, alpha);
        }
    return s;
}

std::uint32_t checksum(SDL_Renderer *renderer) {
    std::uint32_t sum = 0;
    if (SDL_Surface *shot = SDL_RenderReadPixels(renderer, nullptr)) {
        const auto *p = static_cast<const std::uint8_t *>(shot->pixels);
        for (int y = 0; y < shot->h; ++y)
            for (int x = 0; x < shot->pitch; ++x) sum = sum * 31 + p[y * shot->pitch + x];
        SDL_DestroySurface(shot);
    }
    return sum;
}
} // namespace

int main() {
    apx_usb_init();
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("sdl-demo: SDL_Init failed: %s\n", SDL_GetError());
        for (;;) apx_debug_poll();
    }
    SDL_Window *window = SDL_CreateWindow("sdl-demo", 480, 360, 0); // fullscreen at the panel size, whatever is asked
    SDL_Renderer *renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer) {
        std::printf("sdl-demo: window/renderer failed: %s\n", SDL_GetError());
        for (;;) apx_debug_poll();
    }
    int w = 0, h = 0;
    SDL_GetWindowSize(window, &w, &h);
    SDL_Log("sdl-demo: SDL %d.%d.%d, video '%s', renderer '%s', window %dx%d", SDL_MAJOR_VERSION, SDL_MINOR_VERSION,
            SDL_MICRO_VERSION, SDL_GetCurrentVideoDriver(), SDL_GetRendererName(renderer), w, h);

    Texture pen(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h));
    SDL_SetTextureBlendMode(pen.get(), SDL_BLENDMODE_BLEND);
    SDL_SetRenderTarget(renderer, pen.get());
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
    SDL_RenderClear(renderer);
    SDL_SetRenderTarget(renderer, nullptr);
    Surface sprite_surface = make_sprite();
    Texture sprite(SDL_CreateTextureFromSurface(renderer, sprite_surface.get()));

    float x = w / 2.f, y = h / 2.f, vx = 1.7f, vy = 1.1f, angle = 0;
    bool keys[4] = {}, manual = false, running = true;
    int colour = 0, frames = 0, total_frames = 0;
    const SDL_Color colours[] = {{255, 80, 80, 255}, {80, 255, 120, 255}, {90, 160, 255, 255}, {255, 230, 60, 255}};
    Uint64 report_at = SDL_GetTicks() + 2000;
    Uint64 stage_ns[5] = {};
    const char *const stage_names[5] = {"input+pen", "gradient", "pen layer", "sprite+text", "present"};
    float prev_x = x, prev_y = y;

    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP: {
                bool down = e.type == SDL_EVENT_KEY_DOWN;
                SDL_Log("sdl-demo: key %s %s", SDL_GetScancodeName(e.key.scancode), down ? "down" : "up");
                switch (e.key.scancode) {
                case SDL_SCANCODE_UP: keys[0] = down; break;
                case SDL_SCANCODE_DOWN: keys[1] = down; break;
                case SDL_SCANCODE_LEFT: keys[2] = down; break;
                case SDL_SCANCODE_RIGHT: keys[3] = down; break;
                case SDL_SCANCODE_SPACE:
                    if (down) colour = (colour + 1) % 4;
                    break;
                default: break;
                }
                manual = true;
                break;
            }
            default: break;
            }
        }
        if (manual) {
            x += (keys[3] - keys[2]) * 2.5f;
            y += (keys[1] - keys[0]) * 2.5f;
        } else {
            x += vx;
            y += vy;
            if (x < 12 || x > w - 12) vx = -vx;
            if (y < 12 || y > h - 12) vy = -vy;
        }
        x = SDL_clamp(x, 12.f, w - 12.f);
        y = SDL_clamp(y, 12.f, h - 12.f);
        angle += 4;

        Uint64 t0 = SDL_GetTicksNS();
        // Pen layer: a trail, like Scratch's pen.
        SDL_SetRenderTarget(renderer, pen.get());
        const SDL_Color &c = colours[colour];
        SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, 255);
        SDL_RenderLine(renderer, prev_x, prev_y, x, y);
        SDL_SetRenderTarget(renderer, nullptr);
        prev_x = x;
        prev_y = y;

        // Background: a gradient in 8-pixel bands of filled rectangles. (A full-screen colour-interpolated SDL_RenderGeometry costs
        // about a second here: SDL's software rasteriser does four 64-bit divisions per pixel, and this CPU divides 64-bit numbers in
        // software. Keep geometry small; see sdl/README.md.)
        Uint64 t1 = SDL_GetTicksNS();
        for (int band = 0; band < h; band += 8) {
            float f = float(band) / h;
            SDL_SetRenderDrawColor(renderer, Uint8(13 + 50 * f), Uint8(20 - 8 * f), Uint8(64 - 13 * f), 255);
            SDL_FRect r{0, float(band), float(w), 8};
            SDL_RenderFillRect(renderer, &r);
        }
        // A small colour-interpolated triangle still exercises SDL_RenderGeometry.
        const SDL_FColor c0{1, 0.2f, 0.2f, 1}, c1{0.2f, 1, 0.2f, 1}, c2{0.2f, 0.2f, 1, 1};
        SDL_Vertex v[3] = {{{w - 40.f, h - 8.f}, c0, {}}, {{w - 8.f, h - 8.f}, c1, {}}, {{w - 24.f, h - 36.f}, c2, {}}};
        SDL_RenderGeometry(renderer, nullptr, v, 3, nullptr, 0);
        Uint64 t2 = SDL_GetTicksNS();
        SDL_RenderTexture(renderer, pen.get(), nullptr, nullptr);
        Uint64 t3 = SDL_GetTicksNS();
        SDL_FRect dst{x - 12, y - 12, 24, 24};
        SDL_SetTextureAlphaMod(sprite.get(), static_cast<Uint8>(160 + 95 * std::sin(angle * 0.02f)));
        SDL_RenderTextureRotated(renderer, sprite.get(), nullptr, &dst, angle, nullptr, SDL_FLIP_NONE);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        char status[48];
        std::snprintf(status, sizeof(status), "SDL3 %s", manual ? "KEYS" : "AUTO");
        SDL_RenderDebugText(renderer, 4, 4, status);
        Uint64 t4 = SDL_GetTicksNS();
        SDL_RenderPresent(renderer);
        Uint64 t5 = SDL_GetTicksNS();
        stage_ns[0] += t1 - t0; stage_ns[1] += t2 - t1; stage_ns[2] += t3 - t2; stage_ns[3] += t4 - t3; stage_ns[4] += t5 - t4;
        ++frames;
        ++total_frames;

        if (SDL_GetTicks() >= report_at) {
            if (total_frames < 200 || total_frames % 400 < 40)
                SDL_Log("sdl-demo: %.1f fps, heap %lu KiB, frame checksum %08lx", frames / 2.0, heap_used() / 1024,
                        static_cast<unsigned long>(checksum(renderer)));
            else
                SDL_Log("sdl-demo: %.1f fps, heap %lu KiB", frames / 2.0, heap_used() / 1024);
            if (frames) {
                char line[160];
                int n = 0;
                for (int i = 0; i < 5; ++i) {
                    n += std::snprintf(line + n, sizeof(line) - n, "%s %lu ms  ", stage_names[i],
                                       static_cast<unsigned long>(stage_ns[i] / frames / 1000000));
                    stage_ns[i] = 0;
                }
                SDL_Log("sdl-demo: per frame: %s", line);
            }
            frames = 0;
            report_at += 2000;
        }
    }
    SDL_Log("sdl-demo: quit after %d frames", total_frames);
    sprite.reset();
    pen.reset();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    for (;;) apx_debug_poll();
}
