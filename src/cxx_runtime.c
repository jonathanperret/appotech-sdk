/* Static constructors for C++ images. src/startup.S calls this (built as startup_cxx.o with -DAPX_RUN_CONSTRUCTORS) after
 * apx_runtime_init() and before main(). The tables come from the main linker script; crtbegin.o contributes frame_dummy, which
 * registers .eh_frame with libgcc's unwinder so exceptions work. Destructors are not run: main() never returns to an exit path. */
typedef void (*apx_ctor_fn)(void);
extern apx_ctor_fn __preinit_array_start[],__preinit_array_end[],__init_array_start[],__init_array_end[];
void apx_run_constructors(void);
void apx_run_constructors(void) {
    for(apx_ctor_fn *fn=__preinit_array_start;fn<__preinit_array_end;++fn)(*fn)();
    for(apx_ctor_fn *fn=__init_array_start;fn<__init_array_end;++fn)(*fn)();
}
