/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/mediatek/mt6789/fw_trampoline.S - EL1h firmware start,
 * then boot the kernel.
 *
 * Entered at EL1h from armv8_switch_to_el1, with x0 = FDT
 * address. The EL switch (armv8_switch_to_el1_m) turns the MMU
 * off and sets SPSR_EL2 to EL1h, so this runs with the MMU off,
 * at EL1h, with SP_EL1 migrated from U-Boot's EL2 stack. Only
 * physical addresses work here; U-Boot's image is at its link
 * address, so code fetches and the .data/.bss globals (the
 * stashed kernel entry) are reachable.
 *
 * Calls loki_fw_start, the EL1h SMC phase (SCP, SPM, modem,
 * late EMIMPU). The SMCs only accept EL1h; that is why this
 * runs here and not at EL2. On success, jumps to the kernel
 * entry in loki_fw_kernel_ep, with x0 = FDT, x1-x3 = 0. On
 * failure, hangs; there is no EL2 to return to, and the boot
 * must not continue to a kernel without its firmware. The
 * failure was already logged by loki_fw_start.
 */

#include <linux/linkage.h>
#include <config.h>

ENTRY(loki_fw_el1_trampoline)
	/* Save the FDT address; loki_fw_start may clobber x0. */
	mov	x19, x0
	bl	loki_fw_start
	/* loki_fw_start returns 0 on success, negative errno on
	 * failure. */
	cbnz	w0, .Lfw_start_failed
	/* Jump to the kernel: x0 = FDT, x1-x3 = 0. */
	mov	x0, x19
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	ldr	x4, =loki_fw_kernel_ep
	ldr	x4, [x4]
	br	x4
.Lfw_start_failed:
	/* Cannot return to EL2. Hang. */
	wfi
	b	.Lfw_start_failed
ENDPROC(loki_fw_el1_trampoline)
