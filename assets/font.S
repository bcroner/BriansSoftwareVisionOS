/* SPDX-License-Identifier: AGPL-3.0-or-later */
.section .rodata.font, "a"
.balign 8
.global font_blob
font_blob:
    .incbin "assets/font.bin"
.section .note.GNU-stack, "", %progbits
