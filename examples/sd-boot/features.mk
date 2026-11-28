# One fixed FatFs code page keeps the launcher's own extra-RAM footprint small, so less of a new image has to be staged.
FATFS_CODE_PAGE ?= 437
