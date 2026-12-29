/* SPDX-License-Identifier: GPL-2.0-only */
.section .rodata, "a"
.balign 8
.global _binary_matisse_board_dtb_start
.global _binary_matisse_board_dtb_end
_binary_matisse_board_dtb_start:
.incbin "arch/arm64/kernel/matisse-board.dtb"
_binary_matisse_board_dtb_end:
