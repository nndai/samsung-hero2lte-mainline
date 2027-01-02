/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __ASM_HERO2LTE_TLBI_H
#define __ASM_HERO2LTE_TLBI_H

#ifdef CONFIG_ARM64_HERO2LTE_TLBI
#define HERO2LTE_TLB_RETRIES	8

#ifndef __ASSEMBLER__
/* One writer per CPU and exception level, with interrupts masked. */
struct hero2lte_tlb_stats {
	unsigned long last;
	unsigned long retries;
	unsigned long iabt;
	unsigned long dabt;
	unsigned long exhausted;
	unsigned long pc;
	unsigned long esr;
};
#endif
#endif /* CONFIG_ARM64_HERO2LTE_TLBI */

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
