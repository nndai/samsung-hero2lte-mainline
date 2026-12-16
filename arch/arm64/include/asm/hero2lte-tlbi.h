/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __ASM_HERO2LTE_TLBI_H
#define __ASM_HERO2LTE_TLBI_H

/* Live TTBR1/ASID updates, following the Exynos8890 3.18 and 4.4 trees.
 * Keep the surrounding 7.3 TTBR0 reservations and barriers in the caller.
 */
#ifdef __ASSEMBLER__
	.macro hero2lte_write_ttbr1, reg
#ifdef CONFIG_ARM64_HERO2LTE_TLBI
	tlbi	vae1, xzr
	dsb	nsh
	tlbi	vae1, xzr
#endif
	msr	ttbr1_el1, \reg
#ifdef CONFIG_ARM64_HERO2LTE_TLBI
	tlbi	vae1, xzr
	isb
#endif
	.endm
#else
#include <asm/sysreg.h>

static __always_inline void hero2lte_write_ttbr1(unsigned long value)
{
#ifdef CONFIG_ARM64_HERO2LTE_TLBI
	asm volatile("tlbi vae1, xzr\n"
		     "dsb nsh\n"
		     "tlbi vae1, xzr\n"
		     "msr ttbr1_el1, %0\n"
		     "tlbi vae1, xzr\n"
		     "isb" : : "r" (value) : "memory");
#else
	write_sysreg(value, ttbr1_el1);
#endif
}
#endif
#endif
