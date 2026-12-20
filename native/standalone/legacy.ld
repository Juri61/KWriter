/* Keep ARM REL and PLT relocations contiguous for older eager loaders. */
SECTIONS { .rel.plt : { *(.rel.plt) } } INSERT AFTER .rel.dyn;
