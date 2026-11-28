# C++ runtime acceptance (main.cpp). libstdc++ and the C runtime live in CODEC_RAM (linker/cxx/apx_lang.ld): launch with
# --reclaim-jpeg-ram. The default 16 KiB heap is what the standard 128 KiB runtime window leaves; LAYOUT=large has room for more.
HEAP_SIZE ?= 16384
