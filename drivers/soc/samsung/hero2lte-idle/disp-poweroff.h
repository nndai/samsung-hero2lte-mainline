/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Samsung Electronics, Exynos8890 PWRCAL (donor commit 57af758d).
 * Off halves of disp0_prev(), disp1_prev() and blkpwr_disable().
 * Offsets from S5E8890-cmusfr.h and S5E8890-pmusfr.h.
 */
struct disp_clock_write {
	u16 offset;
	u32 clear;
	u32 set;
};

static const struct disp_clock_write disp0_prev[] = {
	{ 0x2000, 0, BIT(0) }, /* QCH_CTRL_AXI_LH_ASYNC_MI_DISP0SFR */
	{ 0x2004, 0, BIT(0) }, /* QCH_CTRL_CMU_DISP0 */
	{ 0x2008, 0, BIT(0) }, /* QCH_CTRL_PMU_DISP0 */
	{ 0x200c, 0, BIT(0) }, /* QCH_CTRL_SYSREG_DISP0 */
	{ 0x2010, 0, BIT(0) }, /* QCH_CTRL_DECON0 */
	{ 0x2014, 0, BIT(0) }, /* QCH_CTRL_VPP0_G0 */
	{ 0x2018, 0, BIT(0) }, /* QCH_CTRL_VPP0_G1 */
	{ 0x2020, 0, BIT(0) }, /* QCH_CTRL_DSIM0 */
	{ 0x2024, 0, BIT(0) }, /* QCH_CTRL_DSIM1 */
	{ 0x2028, 0, BIT(0) }, /* QCH_CTRL_DSIM2 */
	{ 0x202c, 0, BIT(0) }, /* QCH_CTRL_HDMI */
	{ 0x2030, 0, BIT(0) }, /* QCH_CTRL_DP */
	{ 0x2034, 0, BIT(0) }, /* QCH_CTRL_PPMU_DISP0_0 */
	{ 0x203c, 0, BIT(0) }, /* QCH_CTRL_PPMU_DISP0_1 */
	{ 0x2040, 0, BIT(0) }, /* QCH_CTRL_SMMU_DISP0_0 */
	{ 0x2044, 0, BIT(0) }, /* QCH_CTRL_SMMU_DISP0_1 */
	{ 0x2048, 0, BIT(0) }, /* QCH_CTRL_SFW_DISP0_0 */
	{ 0x204c, 0, BIT(0) }, /* QCH_CTRL_SFW_DISP0_1 */
	{ 0x2050, 0, BIT(0) }, /* QCH_CTRL_LH_ASYNC_SI_R_TOP_DISP */
	{ 0x2054, 0, BIT(0) }, /* QCH_CTRL_LH_ASYNC_SI_TOP_DISP */
	{ 0x0200, BIT(12), BIT(27) }, /* CLK_CON_MUX_DISP_PLL */
	{ 0x0204, BIT(12), BIT(27) }, /* CLK_CON_MUX_ACLK_DISP0_0_400_USER */
	{ 0x0208, BIT(12), BIT(27) }, /* CLK_CON_MUX_ACLK_DISP0_1_400_USER */
	{ 0x020c, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP0_DECON0_ECLK0_USER */
	{ 0x0210, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP0_DECON0_VCLK0_USER */
	{ 0x0214, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP0_DECON0_VCLK1_USER */
	{ 0x0218, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP0_HDMI_AUDIO_USER */
	{ 0x0258, BIT(12), BIT(27) }, /* CLK_CON_MUX_ACLK_DISP0_1_400_DISP0 */
	{ 0x025c, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP0_DECON0_ECLK0_DISP0 */
	{ 0x0260, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP0_DECON0_VCLK0_DISP0 */
	{ 0x0264, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP0_DECON0_VCLK1_DISP0 */
	{ 0x0268, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP0_HDMI_AUDIO_DISP0 */
	{ 0x0228, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY0_BITCLKDIV2_USER_DISP0 */
	{ 0x0234, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY1_BITCLKDIV2_USER_DISP0 */
	{ 0x0240, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY2_BITCLKDIV2_USER_DISP0 */
	{ 0x021c, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_HDMIPHY_PIXEL_CLKO_USER */
	{ 0x0220, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_HDMIPHY_TMDS_CLKO_USER */
	{ 0x0224, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY0_RXCLKESC0_USER */
	{ 0x022c, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY0_BITCLKDIV8_USER */
	{ 0x0230, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY1_RXCLKESC0_USER */
	{ 0x0238, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY1_BITCLKDIV8_USER */
	{ 0x023c, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY2_RXCLKESC0_USER */
	{ 0x0244, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY2_BITCLKDIV8_USER */
	{ 0x0248, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_DPPHY_CH0_TXD_CLK_USER */
	{ 0x024c, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_DPPHY_CH1_TXD_CLK_USER */
	{ 0x0250, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_DPPHY_CH2_TXD_CLK_USER */
	{ 0x0254, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_DPPHY_CH3_TXD_CLK_USER */
};

static const struct disp_clock_write disp1_prev[] = {
	{ 0x2000, 0, BIT(0) }, /* QCH_CTRL_AXI_LH_ASYNC_MI_DISP1SFR */
	{ 0x2004, 0, BIT(0) }, /* QCH_CTRL_CMU_DISP1 */
	{ 0x2008, 0, BIT(0) }, /* QCH_CTRL_PMU_DISP1 */
	{ 0x200c, 0, BIT(0) }, /* QCH_CTRL_SYSREG_DISP1 */
	{ 0x2010, 0, BIT(0) }, /* QCH_CTRL_VPP1_G2 */
	{ 0x2014, 0, BIT(0) }, /* QCH_CTRL_VPP1_G3 */
	{ 0x201c, 0, BIT(0) }, /* QCH_CTRL_DECON1_PCLK_0 */
	{ 0x2020, 0, BIT(0) }, /* QCH_CTRL_DECON1_PCLK_1 */
	{ 0x2028, 0, BIT(0) }, /* QCH_CTRL_PPMU_DISP1_0 */
	{ 0x202c, 0, BIT(0) }, /* QCH_CTRL_PPMU_DISP1_1 */
	{ 0x2030, 0, BIT(0) }, /* QCH_CTRL_SMMU_DISP1_0 */
	{ 0x2034, 0, BIT(0) }, /* QCH_CTRL_SMMU_DISP1_1 */
	{ 0x2038, 0, BIT(0) }, /* QCH_CTRL_SFW_DISP1_0 */
	{ 0x203c, 0, BIT(0) }, /* QCH_CTRL_SFW_DISP1_1 */
	{ 0x2040, 0, BIT(0) }, /* QCH_CTRL_AXI_LH_ASYNC_SI_DISP1_0 */
	{ 0x2044, 0, BIT(0) }, /* QCH_CTRL_AXI_LH_ASYNC_SI_DISP1_1 */
	{ 0x0200, BIT(12), BIT(27) }, /* CLK_CON_MUX_ACLK_DISP1_0_400_USER */
	{ 0x0204, BIT(12), BIT(27) }, /* CLK_CON_MUX_ACLK_DISP1_1_400_USER */
	{ 0x0208, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP1_DECON1_ECLK0_USER */
	{ 0x020c, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP1_DECON1_ECLK1_USER */
	{ 0x0210, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP1_600_USER */
	{ 0x0224, BIT(12), BIT(27) }, /* CLK_CON_MUX_ACLK_DISP1_1_400_DISP1 */
	{ 0x0228, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP1_DECON1_ECLK0_DISP1 */
	{ 0x022c, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DISP1_DECON1_ECLK1_DISP1 */
	{ 0x0230, BIT(12), BIT(27) }, /* CLK_CON_MUX_SCLK_DECON1_ECLK1 */
	{ 0x0214, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY0_BITCLKDIV2_USER_DISP1 */
	{ 0x0218, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY1_BITCLKDIV2_USER_DISP1 */
	{ 0x021c, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_MIPIDPHY2_BITCLKDIV2_USER_DISP1 */
	{ 0x0220, BIT(12), BIT(27) }, /* CLK_CON_MUX_PHYCLK_DISP1_HDMIPHY_PIXEL_CLKO_USER */
};

static int disp_power_off(void __iomem *cmu, void __iomem *pmu,
			  const struct disp_clock_write *steps, size_t count)
{
	u32 state, value;
	size_t i;

	state = readl(pmu + 4) & 0xf;
	if (!state)
		return readl(pmu) & 0xf ? -EIO : 0;
	if (state != 0xf)
		return -EIO;

	for (i = 0; i < count; i++) {
		void __iomem *reg = cmu + steps[i].offset;

		/* Keep the donor's separate clear and set operations. */
		if (steps[i].clear)
			writel(readl(reg) & ~steps[i].clear, reg);
		writel(readl(reg) | steps[i].set, reg);
	}

	writel(2, pmu + 8);
	writel(readl(pmu) & ~0xf, pmu);
	return readl_poll_timeout(pmu + 4, value, !(value & 0xf), 1, 10000);
}
