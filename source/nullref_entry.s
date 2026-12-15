// nullref_entry.s -- the two halves of nullref.c that cannot be written in C.
//
// See nullref.c for what this is for. Offsets here and in NullRefCtx must agree;
// nullref.c has _Static_asserts for the ones used below.
//
// The linker's --wrap (Makefile) sends libnx's process entry here instead of to
// its own exception entry. Anything that is not a null dereference inside
// libsts2.so goes straight on to libnx with every register it needs untouched,
// so crash reports work exactly as before.
//
// On entry, from the kernel:
//   x0 = exception type, x1 = ThreadExceptionFrameA64 (x0..x8, lr, sp, pc, ...)
//   x9..x29 and the vector registers are still the faulting thread's own.
// x2..x8 are in the frame, so they are free to use here.
//
// MIT license; see LICENSE.

#define FRAME_LR     0x48
#define FRAME_SP     0x50
#define FRAME_PC     0x58
#define FRAME_PSTATE 0x60
#define FRAME_ESR    0x6c
#define FRAME_FAR    0x70

#define CTX_LR       0xf0
#define CTX_SP       0xf8
#define CTX_PC       0x100
#define CTX_PSTATE   0x108
#define CTX_FAR      0x110
#define CTX_ESR      0x118
#define CTX_FPCR     0x120
#define CTX_Q        0x130
#define CTX_SIZE     0x330

	.section .text.__wrap___libnx_exception_entry, "ax", %progbits
	.align 2
	.global __wrap___libnx_exception_entry
	.type __wrap___libnx_exception_entry, %function
__wrap___libnx_exception_entry:
	cbz  x1, 9f
	cmp  w0, #0x101                   // ThreadExceptionDesc_Other: data abort
	b.ne 9f
	ldr  x2, [x1, #FRAME_FAR]
	lsr  x2, x2, #12                  // only the first page: null plus a field offset
	cbnz x2, 9f
	adrp x2, sts2_nullref_range
	add  x2, x2, #:lo12:sts2_nullref_range
	ldp  x3, x4, [x2]                 // libsts2.so [start, end); start 0 = switched off
	cbz  x3, 9f
	ldr  x5, [x1, #FRAME_PC]
	cmp  x5, x3
	b.lo 9f
	cmp  x5, x4
	b.hs 9f

	// Save everything on the faulting thread's OWN stack. libnx uses one global
	// buffer and one global stack, which is fine for a crash but not for something
	// two threads may do at once and then carry on from.
	ldr  x6, [x1, #FRAME_SP]
	sub  x2, x6, #CTX_SIZE
	and  x2, x2, #0xfffffffffffffff0

	ldp  x3, x4, [x1, #0x00]
	stp  x3, x4, [x2, #0x00]
	ldp  x3, x4, [x1, #0x10]
	stp  x3, x4, [x2, #0x10]
	ldp  x3, x4, [x1, #0x20]
	stp  x3, x4, [x2, #0x20]
	ldp  x3, x4, [x1, #0x30]
	stp  x3, x4, [x2, #0x30]
	ldr  x3, [x1, #0x40]
	stp  x3, x9, [x2, #0x40]
	stp  x10, x11, [x2, #0x50]
	stp  x12, x13, [x2, #0x60]
	stp  x14, x15, [x2, #0x70]
	stp  x16, x17, [x2, #0x80]
	stp  x18, x19, [x2, #0x90]
	stp  x20, x21, [x2, #0xa0]
	stp  x22, x23, [x2, #0xb0]
	stp  x24, x25, [x2, #0xc0]
	stp  x26, x27, [x2, #0xd0]
	stp  x28, x29, [x2, #0xe0]
	ldr  x3, [x1, #FRAME_LR]
	stp  x3, x6, [x2, #CTX_LR]        // lr, sp
	ldr  w3, [x1, #FRAME_PSTATE]
	stp  x5, x3, [x2, #CTX_PC]        // pc, pstate
	ldr  x3, [x1, #FRAME_FAR]
	ldr  w4, [x1, #FRAME_ESR]
	stp  x3, x4, [x2, #CTX_FAR]       // far, esr
	mrs  x3, fpcr
	mrs  x4, fpsr
	stp  x3, x4, [x2, #CTX_FPCR]
	stp  q0,  q1,  [x2, #(CTX_Q + 0x000)]
	stp  q2,  q3,  [x2, #(CTX_Q + 0x020)]
	stp  q4,  q5,  [x2, #(CTX_Q + 0x040)]
	stp  q6,  q7,  [x2, #(CTX_Q + 0x060)]
	stp  q8,  q9,  [x2, #(CTX_Q + 0x080)]
	stp  q10, q11, [x2, #(CTX_Q + 0x0a0)]
	stp  q12, q13, [x2, #(CTX_Q + 0x0c0)]
	stp  q14, q15, [x2, #(CTX_Q + 0x0e0)]
	stp  q16, q17, [x2, #(CTX_Q + 0x100)]
	stp  q18, q19, [x2, #(CTX_Q + 0x120)]
	stp  q20, q21, [x2, #(CTX_Q + 0x140)]
	stp  q22, q23, [x2, #(CTX_Q + 0x160)]
	stp  q24, q25, [x2, #(CTX_Q + 0x180)]
	stp  q26, q27, [x2, #(CTX_Q + 0x1a0)]
	stp  q28, q29, [x2, #(CTX_Q + 0x1c0)]
	stp  q30, q31, [x2, #(CTX_Q + 0x1e0)]

	// Leave the exception, landing in sts2_nullref_resume(ctx) on that stack. The
	// same three frame fields libnx rewrites for its own handler.
	str  x2, [x1, #0x00]
	str  x2, [x1, #FRAME_SP]
	adrp x3, sts2_nullref_resume
	add  x3, x3, #:lo12:sts2_nullref_resume
	str  x3, [x1, #FRAME_PC]
	mov  w0, wzr
	bl   svcReturnFromException
1:	b    1b

9:	b    __real___libnx_exception_entry
	.size __wrap___libnx_exception_entry, . - __wrap___libnx_exception_entry


// Ordinary thread code again. x0 = sp = the saved context.
	.section .text.sts2_nullref_resume, "ax", %progbits
	.align 2
	.global sts2_nullref_resume
	.type sts2_nullref_resume, %function
sts2_nullref_resume:
	mov  x19, x0
	mov  x29, xzr
	mov  x30, xzr
	bl   sts2_nullref_deliver         // may rewrite x0, x1, fp, lr, sp and pc
	mov  x0, x19

	ldp  x1, x2, [x0, #CTX_FPCR]
	msr  fpcr, x1
	msr  fpsr, x2
	ldp  q0,  q1,  [x0, #(CTX_Q + 0x000)]
	ldp  q2,  q3,  [x0, #(CTX_Q + 0x020)]
	ldp  q4,  q5,  [x0, #(CTX_Q + 0x040)]
	ldp  q6,  q7,  [x0, #(CTX_Q + 0x060)]
	ldp  q8,  q9,  [x0, #(CTX_Q + 0x080)]
	ldp  q10, q11, [x0, #(CTX_Q + 0x0a0)]
	ldp  q12, q13, [x0, #(CTX_Q + 0x0c0)]
	ldp  q14, q15, [x0, #(CTX_Q + 0x0e0)]
	ldp  q16, q17, [x0, #(CTX_Q + 0x100)]
	ldp  q18, q19, [x0, #(CTX_Q + 0x120)]
	ldp  q20, q21, [x0, #(CTX_Q + 0x140)]
	ldp  q22, q23, [x0, #(CTX_Q + 0x160)]
	ldp  q24, q25, [x0, #(CTX_Q + 0x180)]
	ldp  q26, q27, [x0, #(CTX_Q + 0x1a0)]
	ldp  q28, q29, [x0, #(CTX_Q + 0x1c0)]
	ldp  q30, q31, [x0, #(CTX_Q + 0x1e0)]

	// x17 carries the target and is the one register not restored. It is the
	// ABI's scratch register for exactly this; the target, RhpThrowHwEx, reads
	// only x0, x1 and the callee-saved set.
	ldp  x17, x1, [x0, #CTX_PC]
	msr  nzcv, x1
	ldp  x30, x1, [x0, #CTX_LR]
	mov  sp, x1
	ldp  x2,  x3,  [x0, #0x10]
	ldp  x4,  x5,  [x0, #0x20]
	ldp  x6,  x7,  [x0, #0x30]
	ldp  x8,  x9,  [x0, #0x40]
	ldp  x10, x11, [x0, #0x50]
	ldp  x12, x13, [x0, #0x60]
	ldp  x14, x15, [x0, #0x70]
	ldr  x16,      [x0, #0x80]
	ldp  x18, x19, [x0, #0x90]
	ldp  x20, x21, [x0, #0xa0]
	ldp  x22, x23, [x0, #0xb0]
	ldp  x24, x25, [x0, #0xc0]
	ldp  x26, x27, [x0, #0xd0]
	ldp  x28, x29, [x0, #0xe0]
	ldp  x0,  x1,  [x0, #0x00]
	br   x17
	.size sts2_nullref_resume, . - sts2_nullref_resume
