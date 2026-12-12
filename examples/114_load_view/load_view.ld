/* 114_load_view: an initialised RAM section no CMake list names. Its load image follows .data's in flash (AT); the
   flash artefacts carry it because the linker loads it (Kvasir_SDK cmake/tools/elf_image.py). main() checks the load
   image in flash and copies it to RAM itself - no startup code knows this section. */
SECTIONS {
    .load_view_check : AT(_LINKER_INTERN_data_end_flash_) {
        . = ALIGN(4);
        _LINKER_load_view_check_start_ = .;
        KEEP(*(.load_view_check))
        . = ALIGN(4);
        _LINKER_load_view_check_end_ = .;
    } > ram
    _LINKER_load_view_check_load_ = LOADADDR(.load_view_check);
}
INSERT AFTER .data;
/* The image end moves past the section (Kvasir_SDK common.ld `_LINKER_image_end_flash_`, what Kvasir code and
   elf_image.py's image end check read). Outside the inserted SECTIONS, so lld appends it after the chip's script: the
   last assignment wins, and MAX keeps whatever the chip's script loads after .data. */
_LINKER_image_end_flash_ = MAX(_LINKER_INTERN_image_end_flash_, LOADADDR(.load_view_check) + SIZEOF(.load_view_check));
