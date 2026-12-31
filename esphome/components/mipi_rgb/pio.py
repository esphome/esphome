"""PIO programs for indexed RP2350 RGB scanout."""

PIO_SOURCE = """
; Adapted from Pimoroni Presto st7701_timing and st7701_parallel (see LICENSE.txt).
; Each timing word contains VSYNC, HSYNC, 14 bits of delay and an instruction
; with clock side-set high. IRQ 4 synchronises the two state machines.
.program rgb_sync
.side_set 1
.wrap_target
    out pins, 2         side 0
    out x, 14           side 1
delay_loop:
    nop                 side 0
    jmp x-- delay_loop  side 1
    out exec, 16        side 0
.wrap

; Build one aligned SRAM palette address from each little-endian byte.
; Y is the palette base >> 10. Autopush after 10 shifted bits.
.program rgb_index
.wrap_target
    mov isr, y
    out x, 8
    in x, 8
    in null, 2
.wrap

; Four cycles per pixel. Reverse the bits for the panel bus and hold DE high.
.program rgb_colour
.side_set 1
.wrap_target
    mov x, y            side 1
    mov pins, null      side 1
    wait 1 irq 4        side 1
pixel:
    out isr, 32         side 1
    mov pins, ::isr     side 1 [1]
    jmp x-- pixel       side 1
.wrap
"""
