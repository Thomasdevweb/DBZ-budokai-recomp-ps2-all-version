# Minimal EE start-up code for the self-test homebrew (written for this
# project; same kernel calls as a standard PS2 crt0).
        .set noreorder
        .text
        .globl _start
        .ent _start
_start:
        # zero .bss
        lui   $t0, %hi(__bss_start)
        addiu $t0, $t0, %lo(__bss_start)
        lui   $t1, %hi(_end)
        addiu $t1, $t1, %lo(_end)
1:      sltu  $t2, $t0, $t1
        beq   $t2, $zero, 2f
        nop
        sw    $zero, 0($t0)
        b     1b
        addiu $t0, $t0, 4
2:      # SetupThread(gp = 0, stack = -1 (end of RAM), size = 64 KiB, args = 0, root = 0)
        move  $a0, $zero
        addiu $a1, $zero, -1
        lui   $a2, 0x1
        move  $a3, $zero
        move  $t0, $zero
        addiu $v1, $zero, 60
        syscall
        move  $sp, $v0
        # SetupHeap(_end, -1)
        lui   $a0, %hi(_end)
        addiu $a0, $a0, %lo(_end)
        addiu $a1, $zero, -1
        addiu $v1, $zero, 61
        syscall
        # FlushCache(0)
        move  $a0, $zero
        addiu $v1, $zero, 100
        syscall
        jal   main
        nop
        # Exit(main's return value)
        move  $a0, $v0
        addiu $v1, $zero, 4
        syscall
3:      b     3b
        nop
        .end _start
