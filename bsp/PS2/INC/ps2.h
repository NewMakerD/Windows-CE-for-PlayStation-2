//
// ps2.h - PlayStation 2 (Emotion Engine, MIPS R5900) definitions for the
// PS2CE OAL. Safe to include from C and from MIPS assembler sources.
//
#ifndef __PS2_H_
#define __PS2_H_

// --- System tick ------------------------------------------------------------
// The scheduler tick is EE timer 0 through the INTC (hardware interrupt 0,
// IP2): BUSCLK / 16 = 9.216 MHz, compare match every 9216 counts = 1 ms.
// COP0 Count runs at the EE core clock (294.912 MHz) and drives the
// performance counter.
#define PS2_EE_CLOCK_HZ             294912000
#define RESCHED_PERIOD              1           // milliseconds per scheduler tick
#define OEM_COUNT_1MS               294912      // Count increments per millisecond
#define RESCHED_INCREMENT           (OEM_COUNT_1MS * RESCHED_PERIOD)
#define OEM_CLOCK_FREQ              PS2_EE_CLOCK_HZ
#define PS2_IDLE_REPORT_COUNTS      (OEM_COUNT_1MS * 100)   // OEMIdle reports a missing tick after 100 ms

// --- EE timer 0 ---------------------------------------------------------------
#define PS2_T0_COUNT                0xB0000000
#define PS2_T0_MODE                 0xB0000010
#define PS2_T0_COMP                 0xB0000020
#define PS2_TMODE_BUSCLK_16         0x0001      // clock: 147.456 MHz / 16
#define PS2_TMODE_ZRET              0x0040      // clear the counter on a compare match
#define PS2_TMODE_CUE               0x0080      // count
#define PS2_TMODE_CMPE              0x0100      // interrupt on a compare match
#define PS2_TMODE_EQUF              0x0400      // compare flag, written with 1 to clear
#define PS2_TMODE_OVFF              0x0800      // overflow flag, written with 1 to clear
#define PS2_T0_TICK_MODE            0x0DC1      // BUSCLK_16 | ZRET | CUE | CMPE | EQUF | OVFF
#define PS2_T0_COUNTS_PER_TICK      9216        // 1 ms at 9.216 MHz
#define PS2_INTC_TIM0               0x0200      // INTC source 9: timer 0
#define PS2_HWINT_INTC              0           // CE hardware interrupt 0 = IP2 = INTC

// --- MMU --------------------------------------------------------------------
#define PS2_TLB_ENTRIES             48

// Stack for the C code StartUp runs before KernelStart (oalpatch.c). ceboot's
// stack is a kuseg address mapped by the BIOS TLB entries StartUp drops, so
// StartUp switches to this unused KSEG0 page below the boot info page.
#define PS2_STARTUP_STACK           0x800FEFF0

// --- COP0 Status ------------------------------------------------------------
// On the R5900 interrupts need IE *and* EIE (bit 16). The R4000-class kernel
// only toggles IE, so EIE is kept set in Status and in the kernel's BasePSR.
#define PS2_STATUS_EIE              0x00010000
#define PS2_STATUS_STARTUP          0x10010000  // CU0 | EIE, IE clear, all IM clear

// Kernel data page (KPAGE_BASE 0xFFFFD000 on MIPS R4000-class kernels):
// BasePSR is the Status value used by INTERRUPTS_ON/OFF and exception return.
#define PS2_KDATA_BASEPSR           0xFFFFD890

// --- Exception vectors ------------------------------------------------------
// The kernel writes a stub to GeneralException at the common vector (0x180):
// "lui k0 / ori k0 / jr k0 / nop", preceded by two nops in the R4100 kernel.
// The R5900 sends interrupts to their own vector at 0x200, which the kernel
// never fills in, so the OAL copies the stub there.
#define PS2_VECTOR_COMMON_KSEG1     0xA0000180
#define PS2_VECTOR_INTERRUPT_KSEG1  0xA0000200
#define PS2_VECTOR_SCAN_WORDS       8
#define PS2_OPCODE_HI_MASK          0xFFFF0000
#define PS2_LUI_K0                  0x3C1A0000  // lui k0, imm
#define PS2_ORI_K0_K0               0x375A0000  // ori k0, k0, imm
#define PS2_JR_K0                   0x03400008  // jr  k0

// --- EE interrupt and DMA controllers ---------------------------------------
#define PS2_INTC_STAT               0xB000F000
#define PS2_INTC_MASK               0xB000F010
#define PS2_D_STAT                  0xB000E010

// DMA channel 2 (GIF): normal-mode transfers of GIF packets to the GS.
#define PS2_D2_CHCR                 0xB000A000
#define PS2_D2_MADR                 0xB000A010
#define PS2_D2_QWC                  0xB000A020
#define PS2_DMA_CHCR_STR            0x00000100  // transfer in progress
#define PS2_DMA_CHCR_SEND           0x00000101  // STR, from memory, normal mode
#define PS2_DMA_MAX_SPINS           1000000

// --- EE serial port (debug output; PCSX2 logs it as EE SIO) -----------------
#define PS2_SIO_ISR                 0xB000F130
#define PS2_SIO_TXFIFO              0xB000F180
#define PS2_SIO_TX_FULL_MASK        0xF000
#define PS2_SIO_TX_FULL             0x8000
#define PS2_SIO_MAX_SPINS           100000

// --- GS privileged registers (64-bit; write them with PS2GsWrite64) ---------
#define PS2_GS_PMODE                0xB2000000
#define PS2_GS_SMODE2               0xB2000020
#define PS2_GS_DISPFB1              0xB2000070
#define PS2_GS_DISPLAY1             0xB2000080
#define PS2_GS_DISPFB2              0xB2000090
#define PS2_GS_DISPLAY2             0xB20000A0
#define PS2_GS_BGCOLOR              0xB20000E0

// GUI display (oalgs.c): read circuit 1 alone, opaque; interlaced FIELD mode,
// where each field reads every other line of one full-height frame (FFMD 1,
// "frame mode", would read every line and show half the frame, doubled).
#define PS2_PMODE_CIRCUIT1          0x0000FF25  // EN1, CRTMD 1, MMOD 1, ALP 0xFF
// Flicker filter: circuit 2 reads the same frame one line lower and the two
// are mixed half and half, so a one-line detail shows in both fields.
#define PS2_PMODE_FILTERED          0x00008027  // EN1, EN2, CRTMD 1, MMOD 1, SLBG 0 (circuit 2), ALP 0x80
#define PS2_SMODE2_FIELD            0x00000001  // INT 1, FFMD 0

// GS memory: ceboot's text screen (ps2sdk init_scr: 640 x 224 PSMCT32 from
// address 0) stays where it is, the desktop frame lies 1 MB up. Both stay
// intact, so the TV switches between them with register writes alone.
#define PS2_GS_GUI_ADDRESS          0x00100000
#define PS2_GS_GUI_FBP              (PS2_GS_GUI_ADDRESS / 8192)  // DISPFB FBP: 2048-word pages
#define PS2_GS_GUI_DBP              (PS2_GS_GUI_ADDRESS / 256)   // BITBLTBUF DBP: 64-word blocks
// ceboot's text screen as ps2sdk's init_scr shows it: read circuit 2 alone.
#define PS2_PMODE_CONSOLE           0x0000FF62

// Text console switch: every 32 ms the tick interrupt looks at the controller
// (PS2DebugPoll, oalpad.c); L3+R3 switches the TV between desktop and console.
#define PS2_DEBUG_POLL_MASK         31          // poll when (ticks & mask) == 0

// Frame buffer of the display driver in main RAM, reserved in CONFIG.BIB.
#define PS2_FRAMEBUFFER_PHYS        0x01F00000
#define PS2_FRAMEBUFFER_SIZE        0x00100000

// Sound DMA buffer (oalsnd.c): the top 64 KB of that reserved RAM. The
// display driver's frame and the GS staging band stay below it (oalgs.c).
#define PS2_SND_DMA_SIZE            0x00010000
#define PS2_SND_DMA_PHYS            (PS2_FRAMEBUFFER_PHYS + PS2_FRAMEBUFFER_SIZE - PS2_SND_DMA_SIZE)

// --- DMA channel 5, SIF0: the IOP writes into EE RAM (oalpad.c) -------------
#define PS2_D5_CHCR                 0xB000C000
#define PS2_D5_QWC                  0xB000C020
// Destination chain mode: the IOP sends a tag with the EE address before each
// block. STR, TIE, MOD chain, towards memory - what the BIOS's SifSetDChain sets.
#define PS2_D5_CHCR_SIF0_CHAIN      0x00000184

// --- DMA channel 6, SIF1: the EE writes into IOP RAM (oalsnd.c, sif.s) -------
// Normal mode, from memory (PS2_DMA_CHCR_SEND). The data starts with an IOP
// DMA tag; the IOP's SIF1 channel stays armed in chain mode and stores each
// part where its tag says (ps2snd_proto.h).
#define PS2_D6_CHCR                 0xB000C400
#define PS2_D6_MADR                 0xB000C410
#define PS2_D6_QWC                  0xB000C420

// The wave driver's interrupt: the tick raises SYSINTR_PS2_AUDIO this often
// while it plays (PS2SoundTick, oalsnd.c), standing in for a DMA interrupt.
#define PS2_SND_IRQ_PERIOD_MS       10

// --- GS general registers written through the GIF (A+D addresses) -----------
#define PS2_GS_REG_BITBLTBUF        0x50
#define PS2_GS_REG_TRXPOS           0x51
#define PS2_GS_REG_TRXREG           0x52
#define PS2_GS_REG_TRXDIR           0x53
#define PS2_GS_PSMCT32              0x00
#define PS2_GS_PSMCT16              0x02

// --- Kernel text console on the TV (oalcon.c), GS colours 0x00BBGGRR --------
#define PS2_CON_COLOR_TEXT          0x00FFFFFF  // white: kernel messages
#define PS2_CON_COLOR_OAL           0x00FFE080  // light blue: "PS2CE:" lines of this OAL
#define PS2_CON_COLOR_BANNER        0x0040FFFF  // yellow: "Windows CE ..." lines
#define PS2_CON_COLOR_APP           0x0060FF60  // green: "Hello ..." from applications
#define PS2_CON_COLOR_ERROR         0x004040FF  // red: "Exception ...", "Halting system"
#define PS2_CON_COLOR_BACKGROUND    0x00000000

// PMODE: read circuit 1 on, CRTMD 1, alpha from ALP, blend with BGCOLOR, ALP 0x80.
#define PS2_PMODE_TINT              0x000080A5

// Boot progress colours (GS BGCOLOR, 0x00BBGGRR) blended over ceboot's screen.
#define PS2_COLOR_OEMINIT           0x00A000A0  // purple: the kernel called OEMInit
#define PS2_COLOR_IDLE              0x0000A0C0  // amber: the scheduler reached OEMIdle

#endif // __PS2_H_
