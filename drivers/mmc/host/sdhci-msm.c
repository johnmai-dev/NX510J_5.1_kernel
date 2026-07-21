/*
 * drivers/mmc/host/sdhci-msm.c - Qualcomm SDHCI Platform driver
 *
 * Copyright (c) 2013-2014, The Linux Foundation. All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 and
 * only version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 */

#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/clk.h>
#include <linux/regulator/consumer.h>
#include <linux/mmc/mmc.h>
#include <linux/mmc/host.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <linux/interrupt.h>

#include "sdhci-pltfm.h"

#define CORE_MCI_VERSION		0x50
#define CORE_VERSION_MAJOR_SHIFT	28
#define CORE_VERSION_MAJOR_MASK		(0xf << CORE_VERSION_MAJOR_SHIFT)
#define CORE_VERSION_MINOR_MASK		0xff

#define CORE_HC_MODE		0x78
#define HC_MODE_EN		0x1
#define FF_CLK_SW_RST_DIS	BIT(13)
#define CORE_POWER		0x0
#define CORE_SW_RST		BIT(7)
#define CORE_VENDOR_SPEC_FUNC2	0x110
#define HC_SW_RST_WAIT_IDLE_DIS	BIT(20)
#define HC_SW_RST_REQ		BIT(21)

/* MSM SDHC vendor-specific HS mode / pad control — 3.11 sdhci-msm.c */
#define CORE_IO_PAD_PWR_SWITCH_EN	BIT(15)
#define CORE_HC_MCLK_SEL_DFLT		(2 << 8)
#define CORE_HC_MCLK_SEL_HS400		(3 << 8)
#define CORE_HC_MCLK_SEL_MASK		(3 << 8)
#define CORE_HC_SELECT_IN_EN		BIT(18)
#define CORE_HC_SELECT_IN_HS400		(6 << 19)

/* MCI power-control (byte regs) — 3.11 sdhci-msm.c */
#define CORE_PWRCTL_STATUS	0xDC
#define CORE_PWRCTL_MASK	0xE0
#define CORE_PWRCTL_CLEAR	0xE4
#define CORE_PWRCTL_CTL		0xE8
#define CORE_PWRCTL_BUS_OFF	0x01
#define CORE_PWRCTL_BUS_ON	BIT(1)
#define CORE_PWRCTL_IO_LOW	BIT(2)
#define CORE_PWRCTL_IO_HIGH	BIT(3)
#define CORE_PWRCTL_BUS_SUCCESS	0x01
#define CORE_PWRCTL_BUS_FAIL	BIT(1)
#define CORE_PWRCTL_IO_SUCCESS	BIT(2)
#define CORE_PWRCTL_IO_FAIL	BIT(3)

#define MAX_PHASES		16
#define CORE_DLL_LOCK		BIT(7)
#define CORE_DLL_EN		BIT(16)
#define CORE_CDR_EN		BIT(17)
#define CORE_CK_OUT_EN		BIT(18)
#define CORE_CDR_EXT_EN		BIT(19)
#define CORE_DLL_PDN		BIT(29)
#define CORE_DLL_RST		BIT(30)
#define CORE_DLL_CONFIG		0x100
#define CORE_DLL_STATUS		0x108

#define CORE_VENDOR_SPEC	0x10c
#define CORE_CLK_PWRSAVE	BIT(1)

#define CORE_VENDOR_SPEC_CAPABILITIES0	0x11c

#define CDR_SELEXT_SHIFT	20
#define CDR_SELEXT_MASK		(0xf << CDR_SELEXT_SHIFT)
#define CMUX_SHIFT_PHASE_SHIFT	24
#define CMUX_SHIFT_PHASE_MASK	(7 << CMUX_SHIFT_PHASE_SHIFT)

struct sdhci_msm_host {
	struct platform_device *pdev;
	void __iomem *core_mem;	/* MSM SDCC mapped address */
	struct clk *clk;	/* main SD/MMC bus clock */
	struct clk *pclk;	/* SDHC peripheral bus clock */
	struct clk *bus_clk;	/* SDHC bus voter clock */
	struct mmc_host *mmc;
	struct sdhci_pltfm_data sdhci_msm_pdata;
	bool bl_clock_mode;	/* COMMON_CLK missing; keep bootloader HC state */
	int pwr_irq;
	struct delayed_work detect_work;
	struct sdhci_host *host;
	struct regulator *vdd;		/* eMMC VCC (pm8994_l20) */
	struct regulator *vdd_io;	/* eMMC VCCQ (pm8994_s4), often always-on */
	bool vdd_enabled;
	bool vdd_io_enabled;
	bool vdd_io_always_on;
	bool vregs_ok;
};

/* Platform specific tuning */
static inline int msm_dll_poll_ck_out_en(struct sdhci_host *host, u8 poll)
{
	u32 wait_cnt = 50;
	u8 ck_out_en;
	struct mmc_host *mmc = host->mmc;

	/* Poll for CK_OUT_EN bit.  max. poll time = 50us */
	ck_out_en = !!(readl_relaxed(host->ioaddr + CORE_DLL_CONFIG) &
			CORE_CK_OUT_EN);

	while (ck_out_en != poll) {
		if (--wait_cnt == 0) {
			dev_err(mmc_dev(mmc), "%s: CK_OUT_EN bit is not %d\n",
			       mmc_hostname(mmc), poll);
			return -ETIMEDOUT;
		}
		udelay(1);

		ck_out_en = !!(readl_relaxed(host->ioaddr + CORE_DLL_CONFIG) &
				CORE_CK_OUT_EN);
	}

	return 0;
}

static int msm_config_cm_dll_phase(struct sdhci_host *host, u8 phase)
{
	int rc;
	static const u8 grey_coded_phase_table[] = {
		0x0, 0x1, 0x3, 0x2, 0x6, 0x7, 0x5, 0x4,
		0xc, 0xd, 0xf, 0xe, 0xa, 0xb, 0x9, 0x8
	};
	unsigned long flags;
	u32 config;
	struct mmc_host *mmc = host->mmc;

	spin_lock_irqsave(&host->lock, flags);

	config = readl_relaxed(host->ioaddr + CORE_DLL_CONFIG);
	config &= ~(CORE_CDR_EN | CORE_CK_OUT_EN);
	config |= (CORE_CDR_EXT_EN | CORE_DLL_EN);
	writel_relaxed(config, host->ioaddr + CORE_DLL_CONFIG);

	/* Wait until CK_OUT_EN bit of DLL_CONFIG register becomes '0' */
	rc = msm_dll_poll_ck_out_en(host, 0);
	if (rc)
		goto err_out;

	/*
	 * Write the selected DLL clock output phase (0 ... 15)
	 * to CDR_SELEXT bit field of DLL_CONFIG register.
	 */
	config = readl_relaxed(host->ioaddr + CORE_DLL_CONFIG);
	config &= ~CDR_SELEXT_MASK;
	config |= grey_coded_phase_table[phase] << CDR_SELEXT_SHIFT;
	writel_relaxed(config, host->ioaddr + CORE_DLL_CONFIG);

	/* Set CK_OUT_EN bit of DLL_CONFIG register to 1. */
	writel_relaxed((readl_relaxed(host->ioaddr + CORE_DLL_CONFIG)
			| CORE_CK_OUT_EN), host->ioaddr + CORE_DLL_CONFIG);

	/* Wait until CK_OUT_EN bit of DLL_CONFIG register becomes '1' */
	rc = msm_dll_poll_ck_out_en(host, 1);
	if (rc)
		goto err_out;

	config = readl_relaxed(host->ioaddr + CORE_DLL_CONFIG);
	config |= CORE_CDR_EN;
	config &= ~CORE_CDR_EXT_EN;
	writel_relaxed(config, host->ioaddr + CORE_DLL_CONFIG);
	goto out;

err_out:
	dev_err(mmc_dev(mmc), "%s: Failed to set DLL phase: %d\n",
	       mmc_hostname(mmc), phase);
out:
	spin_unlock_irqrestore(&host->lock, flags);
	return rc;
}

/*
 * Find out the greatest range of consecuitive selected
 * DLL clock output phases that can be used as sampling
 * setting for SD3.0 UHS-I card read operation (in SDR104
 * timing mode) or for eMMC4.5 card read operation (in HS200
 * timing mode).
 * Select the 3/4 of the range and configure the DLL with the
 * selected DLL clock output phase.
 */

static int msm_find_most_appropriate_phase(struct sdhci_host *host,
					   u8 *phase_table, u8 total_phases)
{
	int ret;
	u8 ranges[MAX_PHASES][MAX_PHASES] = { {0}, {0} };
	u8 phases_per_row[MAX_PHASES] = { 0 };
	int row_index = 0, col_index = 0, selected_row_index = 0, curr_max = 0;
	int i, cnt, phase_0_raw_index = 0, phase_15_raw_index = 0;
	bool phase_0_found = false, phase_15_found = false;
	struct mmc_host *mmc = host->mmc;

	if (!total_phases || (total_phases > MAX_PHASES)) {
		dev_err(mmc_dev(mmc), "%s: Invalid argument: total_phases=%d\n",
		       mmc_hostname(mmc), total_phases);
		return -EINVAL;
	}

	for (cnt = 0; cnt < total_phases; cnt++) {
		ranges[row_index][col_index] = phase_table[cnt];
		phases_per_row[row_index] += 1;
		col_index++;

		if ((cnt + 1) == total_phases) {
			continue;
		/* check if next phase in phase_table is consecutive or not */
		} else if ((phase_table[cnt] + 1) != phase_table[cnt + 1]) {
			row_index++;
			col_index = 0;
		}
	}

	if (row_index >= MAX_PHASES)
		return -EINVAL;

	/* Check if phase-0 is present in first valid window? */
	if (!ranges[0][0]) {
		phase_0_found = true;
		phase_0_raw_index = 0;
		/* Check if cycle exist between 2 valid windows */
		for (cnt = 1; cnt <= row_index; cnt++) {
			if (phases_per_row[cnt]) {
				for (i = 0; i < phases_per_row[cnt]; i++) {
					if (ranges[cnt][i] == 15) {
						phase_15_found = true;
						phase_15_raw_index = cnt;
						break;
					}
				}
			}
		}
	}

	/* If 2 valid windows form cycle then merge them as single window */
	if (phase_0_found && phase_15_found) {
		/* number of phases in raw where phase 0 is present */
		u8 phases_0 = phases_per_row[phase_0_raw_index];
		/* number of phases in raw where phase 15 is present */
		u8 phases_15 = phases_per_row[phase_15_raw_index];

		if (phases_0 + phases_15 >= MAX_PHASES)
			/*
			 * If there are more than 1 phase windows then total
			 * number of phases in both the windows should not be
			 * more than or equal to MAX_PHASES.
			 */
			return -EINVAL;

		/* Merge 2 cyclic windows */
		i = phases_15;
		for (cnt = 0; cnt < phases_0; cnt++) {
			ranges[phase_15_raw_index][i] =
			    ranges[phase_0_raw_index][cnt];
			if (++i >= MAX_PHASES)
				break;
		}

		phases_per_row[phase_0_raw_index] = 0;
		phases_per_row[phase_15_raw_index] = phases_15 + phases_0;
	}

	for (cnt = 0; cnt <= row_index; cnt++) {
		if (phases_per_row[cnt] > curr_max) {
			curr_max = phases_per_row[cnt];
			selected_row_index = cnt;
		}
	}

	i = (curr_max * 3) / 4;
	if (i)
		i--;

	ret = ranges[selected_row_index][i];

	if (ret >= MAX_PHASES) {
		ret = -EINVAL;
		dev_err(mmc_dev(mmc), "%s: Invalid phase selected=%d\n",
		       mmc_hostname(mmc), ret);
	}

	return ret;
}

static inline void msm_cm_dll_set_freq(struct sdhci_host *host)
{
	u32 mclk_freq = 0, config;

	/* Program the MCLK value to MCLK_FREQ bit field */
	if (host->clock <= 112000000)
		mclk_freq = 0;
	else if (host->clock <= 125000000)
		mclk_freq = 1;
	else if (host->clock <= 137000000)
		mclk_freq = 2;
	else if (host->clock <= 150000000)
		mclk_freq = 3;
	else if (host->clock <= 162000000)
		mclk_freq = 4;
	else if (host->clock <= 175000000)
		mclk_freq = 5;
	else if (host->clock <= 187000000)
		mclk_freq = 6;
	else if (host->clock <= 200000000)
		mclk_freq = 7;

	config = readl_relaxed(host->ioaddr + CORE_DLL_CONFIG);
	config &= ~CMUX_SHIFT_PHASE_MASK;
	config |= mclk_freq << CMUX_SHIFT_PHASE_SHIFT;
	writel_relaxed(config, host->ioaddr + CORE_DLL_CONFIG);
}

/* Initialize the DLL (Programmable Delay Line) */
static int msm_init_cm_dll(struct sdhci_host *host)
{
	struct mmc_host *mmc = host->mmc;
	int wait_cnt = 50;
	unsigned long flags;

	spin_lock_irqsave(&host->lock, flags);

	/*
	 * Make sure that clock is always enabled when DLL
	 * tuning is in progress. Keeping PWRSAVE ON may
	 * turn off the clock.
	 */
	writel_relaxed((readl_relaxed(host->ioaddr + CORE_VENDOR_SPEC)
			& ~CORE_CLK_PWRSAVE), host->ioaddr + CORE_VENDOR_SPEC);

	/* Write 1 to DLL_RST bit of DLL_CONFIG register */
	writel_relaxed((readl_relaxed(host->ioaddr + CORE_DLL_CONFIG)
			| CORE_DLL_RST), host->ioaddr + CORE_DLL_CONFIG);

	/* Write 1 to DLL_PDN bit of DLL_CONFIG register */
	writel_relaxed((readl_relaxed(host->ioaddr + CORE_DLL_CONFIG)
			| CORE_DLL_PDN), host->ioaddr + CORE_DLL_CONFIG);
	msm_cm_dll_set_freq(host);

	/* Write 0 to DLL_RST bit of DLL_CONFIG register */
	writel_relaxed((readl_relaxed(host->ioaddr + CORE_DLL_CONFIG)
			& ~CORE_DLL_RST), host->ioaddr + CORE_DLL_CONFIG);

	/* Write 0 to DLL_PDN bit of DLL_CONFIG register */
	writel_relaxed((readl_relaxed(host->ioaddr + CORE_DLL_CONFIG)
			& ~CORE_DLL_PDN), host->ioaddr + CORE_DLL_CONFIG);

	/* Set DLL_EN bit to 1. */
	writel_relaxed((readl_relaxed(host->ioaddr + CORE_DLL_CONFIG)
			| CORE_DLL_EN), host->ioaddr + CORE_DLL_CONFIG);

	/* Set CK_OUT_EN bit to 1. */
	writel_relaxed((readl_relaxed(host->ioaddr + CORE_DLL_CONFIG)
			| CORE_CK_OUT_EN), host->ioaddr + CORE_DLL_CONFIG);

	/* Wait until DLL_LOCK bit of DLL_STATUS register becomes '1' */
	while (!(readl_relaxed(host->ioaddr + CORE_DLL_STATUS) &
		 CORE_DLL_LOCK)) {
		/* max. wait for 50us sec for LOCK bit to be set */
		if (--wait_cnt == 0) {
			dev_err(mmc_dev(mmc), "%s: DLL failed to LOCK\n",
			       mmc_hostname(mmc));
			spin_unlock_irqrestore(&host->lock, flags);
			return -ETIMEDOUT;
		}
		udelay(1);
	}

	spin_unlock_irqrestore(&host->lock, flags);
	return 0;
}

static int sdhci_msm_execute_tuning(struct sdhci_host *host, u32 opcode)
{
	int tuning_seq_cnt = 3;
	u8 phase, tuned_phases[16], tuned_phase_cnt = 0;
	int rc;
	struct mmc_host *mmc = host->mmc;
	struct mmc_ios ios = host->mmc->ios;

	/*
	 * Tuning is required for SDR104, HS200 and HS400 cards and
	 * if clock frequency is greater than 100MHz in these modes.
	 */
	if (host->clock <= 100 * 1000 * 1000 ||
	    !((ios.timing == MMC_TIMING_MMC_HS200) ||
	      (ios.timing == MMC_TIMING_UHS_SDR104)))
		return 0;

retry:
	/* First of all reset the tuning block */
	rc = msm_init_cm_dll(host);
	if (rc)
		return rc;

	phase = 0;
	do {
		/* Set the phase in delay line hw block */
		rc = msm_config_cm_dll_phase(host, phase);
		if (rc)
			return rc;

		rc = mmc_send_tuning(mmc, opcode, NULL);
		if (!rc) {
			/* Tuning is successful at this tuning point */
			tuned_phases[tuned_phase_cnt++] = phase;
			dev_dbg(mmc_dev(mmc), "%s: Found good phase = %d\n",
				 mmc_hostname(mmc), phase);
		}
	} while (++phase < ARRAY_SIZE(tuned_phases));

	if (tuned_phase_cnt) {
		rc = msm_find_most_appropriate_phase(host, tuned_phases,
						     tuned_phase_cnt);
		if (rc < 0)
			return rc;
		else
			phase = rc;

		/*
		 * Finally set the selected phase in delay
		 * line hw block.
		 */
		rc = msm_config_cm_dll_phase(host, phase);
		if (rc)
			return rc;
		dev_dbg(mmc_dev(mmc), "%s: Setting the tuning phase to %d\n",
			 mmc_hostname(mmc), phase);
	} else {
		if (--tuning_seq_cnt)
			goto retry;
		/* Tuning failed */
		dev_dbg(mmc_dev(mmc), "%s: No tuning point found\n",
		       mmc_hostname(mmc));
		rc = -EIO;
	}

	return rc;
}

static const struct of_device_id sdhci_msm_dt_match[] = {
	{ .compatible = "qcom,sdhci-msm-v4" },
	{ .compatible = "qcom,sdhci-msm" }, /* NX510J stock DT */
	{},
};

MODULE_DEVICE_TABLE(of, sdhci_msm_dt_match);

/*
 * CORE_SW_RST (MCI) already resets the HC. SDHCI_RESET_ALL then hangs forever
 * on this bring-up (clk stable 0x7, CBCR on) — skip ALL, still allow CMD/DAT.
 */
static void sdhci_msm_reset(struct sdhci_host *host, u8 mask)
{
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_msm_host *msm_host = pltfm_host->priv;
	u32 v2;

	if (msm_host && msm_host->bl_clock_mode && (mask & SDHCI_RESET_ALL)) {
		dev_dbg(mmc_dev(host->mmc),
			"NX510J: skip SDHCI_RESET_ALL\n");
		mask &= (u8)~SDHCI_RESET_ALL;
		if (!mask)
			return;
	}
	if (mask & SDHCI_RESET_ALL) {
		v2 = readl_relaxed(host->ioaddr + CORE_VENDOR_SPEC_FUNC2);
		writel_relaxed(v2 | HC_SW_RST_WAIT_IDLE_DIS,
			       host->ioaddr + CORE_VENDOR_SPEC_FUNC2);
		wmb();
	}
	sdhci_reset(host, mask);
	if (mask & SDHCI_RESET_ALL) {
		v2 = readl_relaxed(host->ioaddr + CORE_VENDOR_SPEC_FUNC2);
		writel_relaxed(v2 & ~HC_SW_RST_WAIT_IDLE_DIS,
			       host->ioaddr + CORE_VENDOR_SPEC_FUNC2);
	}
}

static int sdhci_msm_nx510j_vreg_enable(struct sdhci_msm_host *msm)
{
	int ret = 0;

	if (!msm->vregs_ok)
		return 0;
	if (msm->vdd && !msm->vdd_enabled) {
		ret = regulator_enable(msm->vdd);
		if (ret) {
			dev_err(&msm->pdev->dev, "NX510J: vdd enable %d\n", ret);
			return ret;
		}
		msm->vdd_enabled = true;
	}
	if (msm->vdd_io && !msm->vdd_io_enabled) {
		ret = regulator_enable(msm->vdd_io);
		if (ret) {
			dev_err(&msm->pdev->dev, "NX510J: vdd_io enable %d\n",
				ret);
			return ret;
		}
		msm->vdd_io_enabled = true;
	}
	return 0;
}

static int sdhci_msm_nx510j_vreg_disable(struct sdhci_msm_host *msm)
{
	int ret = 0;

	if (!msm->vregs_ok)
		return 0;
	/* vdd-io often always-on for eMMC */
	if (msm->vdd && msm->vdd_enabled) {
		ret = regulator_disable(msm->vdd);
		if (ret)
			dev_err(&msm->pdev->dev, "NX510J: vdd disable %d\n",
				ret);
		else
			msm->vdd_enabled = false;
	}
	if (msm->vdd_io && msm->vdd_io_enabled && !msm->vdd_io_always_on) {
		ret = regulator_disable(msm->vdd_io);
		if (ret)
			dev_err(&msm->pdev->dev, "NX510J: vdd_io disable %d\n",
				ret);
		else
			msm->vdd_io_enabled = false;
	}
	return ret;
}

static int sdhci_msm_nx510j_vreg_init(struct sdhci_msm_host *msm)
{
	struct device *dev = &msm->pdev->dev;
	struct device_node *np = dev->of_node;
	u32 volt[2];
	int ret;

	msm->vdd = devm_regulator_get_optional(dev, "vdd");
	if (IS_ERR(msm->vdd)) {
		ret = PTR_ERR(msm->vdd);
		dev_warn(dev, "NX510J: vdd regulator %d\n", ret);
		msm->vdd = NULL;
		if (ret == -EPROBE_DEFER)
			return ret;
	}
	msm->vdd_io = devm_regulator_get_optional(dev, "vdd-io");
	if (IS_ERR(msm->vdd_io)) {
		ret = PTR_ERR(msm->vdd_io);
		dev_warn(dev, "NX510J: vdd-io regulator %d\n", ret);
		msm->vdd_io = NULL;
		if (ret == -EPROBE_DEFER)
			return ret;
	}
	if (!msm->vdd && !msm->vdd_io) {
		dev_warn(dev, "NX510J: no vdd/vdd-io regulators\n");
		return -ENODEV;
	}

	msm->vdd_io_always_on = of_property_read_bool(np, "qcom,vdd-io-always-on");

	if (msm->vdd && !of_property_read_u32_array(np, "qcom,vdd-voltage-level",
						    volt, 2)) {
		ret = regulator_set_voltage(msm->vdd, volt[0], volt[1]);
		dev_info(dev, "NX510J: vdd set %u-%u uV -> %d\n",
			 volt[0], volt[1], ret);
	}
	if (msm->vdd_io &&
	    !of_property_read_u32_array(np, "qcom,vdd-io-voltage-level",
					volt, 2)) {
		ret = regulator_set_voltage(msm->vdd_io, volt[0], volt[1]);
		dev_info(dev, "NX510J: vdd-io set %u-%u uV -> %d\n",
			 volt[0], volt[1], ret);
	}

	msm->vregs_ok = true;
	/* Power-cycle so eMMC leaves bootloader HS400/transfer state */
	ret = sdhci_msm_nx510j_vreg_enable(msm);
	if (ret)
		return ret;
	msleep(20);
	ret = sdhci_msm_nx510j_vreg_disable(msm);
	if (ret)
		return ret;
	msleep(20);
	ret = sdhci_msm_nx510j_vreg_enable(msm);
	if (ret)
		return ret;
	msleep(20);
	dev_info(dev, "NX510J: vreg power-cycle done (always_on_io=%d)\n",
		 msm->vdd_io_always_on);
	return 0;
}

static irqreturn_t sdhci_msm_pwr_irq(int irq, void *data)
{
	struct sdhci_host *host = data;
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_msm_host *msm_host = pltfm_host->priv;
	u8 status, ack = 0;
	int ret = 0;

	status = readb_relaxed(msm_host->core_mem + CORE_PWRCTL_STATUS);
	writeb_relaxed(status, msm_host->core_mem + CORE_PWRCTL_CLEAR);
	mb();

	if (status & CORE_PWRCTL_BUS_ON) {
		if (msm_host->vregs_ok)
			ret = sdhci_msm_nx510j_vreg_enable(msm_host);
		ack |= ret ? CORE_PWRCTL_BUS_FAIL : CORE_PWRCTL_BUS_SUCCESS;
	}
	if (status & CORE_PWRCTL_BUS_OFF) {
		if (msm_host->vregs_ok) {
			ret = sdhci_msm_nx510j_vreg_disable(msm_host);
			ack |= ret ? CORE_PWRCTL_BUS_FAIL : CORE_PWRCTL_BUS_SUCCESS;
		} else {
			/* No PMIC control — never let HC drop the rail */
			ack |= CORE_PWRCTL_BUS_FAIL;
		}
	}
	if (status & (CORE_PWRCTL_IO_HIGH | CORE_PWRCTL_IO_LOW))
		ack |= CORE_PWRCTL_IO_SUCCESS;

	writeb_relaxed(ack, msm_host->core_mem + CORE_PWRCTL_CTL);
	mb();
	dev_info(mmc_dev(host->mmc),
		 "NX510J: pwr_irq status=0x%02x ack=0x%02x mci=0x%08x vregs=%d\n",
		 status, ack,
		 readl_relaxed(msm_host->core_mem + CORE_POWER),
		 msm_host->vregs_ok);
	return IRQ_HANDLED;
}

static void sdhci_msm_nx510j_ack_pwrctl(struct sdhci_msm_host *msm_host)
{
	u8 status, ctl;

	status = readb_relaxed(msm_host->core_mem + CORE_PWRCTL_STATUS);
	writeb_relaxed(status, msm_host->core_mem + CORE_PWRCTL_CLEAR);
	mb();
	ctl = readb_relaxed(msm_host->core_mem + CORE_PWRCTL_CTL);
	if (status & (CORE_PWRCTL_BUS_ON | CORE_PWRCTL_BUS_OFF))
		ctl |= CORE_PWRCTL_BUS_SUCCESS;
	if (status & (CORE_PWRCTL_IO_HIGH | CORE_PWRCTL_IO_LOW))
		ctl |= CORE_PWRCTL_IO_SUCCESS;
	writeb_relaxed(ctl, msm_host->core_mem + CORE_PWRCTL_CTL);
	mb();
	writeb_relaxed(0x0F, msm_host->core_mem + CORE_PWRCTL_MASK);
	mb();
}

/*
 * On MSM8994 the pwrctl state machine drops eMMC VCC for good once a
 * BUS_OFF request completes (no RPM handler on this bring-up to re-assert
 * it). Never let mmc core power the slot off; always keep 3.3V on.
 */
static void sdhci_msm_set_power(struct sdhci_host *host, unsigned char mode,
				unsigned short vdd)
{
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_msm_host *msm_host = pltfm_host->priv;

	if (msm_host && !msm_host->vregs_ok) {
		dev_dbg(mmc_dev(host->mmc),
			"NX510J: pin power on (ignore %s)\n",
			mode == MMC_POWER_OFF ? "OFF" : "other");
		sdhci_set_power(host, MMC_POWER_ON, MMC_VDD_32_33);
		return;
	}
	sdhci_set_power(host, mode, vdd);
}

static void sdhci_msm_set_clock(struct sdhci_host *host, unsigned int clock)
{
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_msm_host *msm_host = pltfm_host->priv;

	/* Only clamp clock-off when we cannot power-cycle the card */
	if (msm_host && msm_host->bl_clock_mode && !msm_host->vregs_ok &&
	    clock == 0) {
		dev_info(mmc_dev(host->mmc),
			 "NX510J: clamp clock 0 -> 400kHz\n");
		clock = 400000;
	}
	sdhci_set_clock(host, clock);
}

/* from drivers/mmc/core — built-in */
void mmc_set_clock(struct mmc_host *host, unsigned int hz);
void mmc_set_bus_width(struct mmc_host *host, unsigned int width);
int mmc_wait_for_cmd(struct mmc_host *host, struct mmc_command *cmd, int retries);

static void sdhci_msm_nx510j_detect_work(struct work_struct *work)
{
	struct sdhci_msm_host *msm_host =
		container_of(to_delayed_work(work), struct sdhci_msm_host,
			     detect_work);
	struct sdhci_host *host = msm_host->host;
	struct mmc_host *mmc;
	struct mmc_command cmd = {0};
	int err;

	if (!host)
		return;
	mmc = host->mmc;
	mmc->ocr_avail = 0x00FF8000;
	mmc->ocr_avail_mmc = 0x00FF8000;

	if (!msm_host->vregs_ok) {
		void __iomem *gcc = ioremap(NX510J_GCC_BASE, 0x2000);
		if (gcc) {
			u32 gpll4_sts = readl_relaxed(gcc + 0x1DC0);
			u32 apcs = readl_relaxed(gcc + 0x1480);
			dev_info(&msm_host->pdev->dev,
				 "NX510J: GPLL4_MODE=0x%08x APCS_VOTE=0x%08x locked=%d\n",
				 gpll4_sts, apcs, (gpll4_sts >> 30) & 1);
			iounmap(gcc);
		}
	}

	dev_info(&msm_host->pdev->dev,
		 "NX510J: detect_work present=0x%08x pwr=0x%02x clk=0x%04x mci=0x%08x"
		 " int_sts=0x%08x card=%p\n",
		 sdhci_readl(host, SDHCI_PRESENT_STATE),
		 sdhci_readb(host, SDHCI_POWER_CONTROL),
		 sdhci_readw(host, SDHCI_CLOCK_CONTROL),
		 readl_relaxed(msm_host->core_mem + CORE_POWER),
		 sdhci_readl(host, SDHCI_INT_STATUS),
		 mmc->card);

	if (!msm_host->vregs_ok) {
		int r = sdhci_msm_nx510j_vreg_init(msm_host);
		dev_info(&msm_host->pdev->dev,
			 "NX510J: vreg retry -> %d vregs_ok=%d\n",
			 r, msm_host->vregs_ok);
	}

	/* Bootloader left eMMC alive; try CMD0+CMD1 without touching power. */
	mmc_claim_host(mmc);
	mmc_set_bus_width(mmc, MMC_BUS_WIDTH_1);
	mmc_set_clock(mmc, 400000);
	memset(&cmd, 0, sizeof(cmd));
	cmd.opcode = MMC_GO_IDLE_STATE;
	cmd.arg = 0;
	cmd.flags = MMC_CMD_BC;
	err = mmc_wait_for_cmd(mmc, &cmd, 1);
	dev_info(&msm_host->pdev->dev, "NX510J: CMD0 -> %d\n", err);
	memset(&cmd, 0, sizeof(cmd));
	cmd.opcode = MMC_SEND_OP_COND;
	cmd.arg = 0x40FF8000;
	cmd.flags = MMC_RSP_R3 | MMC_CMD_BCR;
	err = mmc_wait_for_cmd(mmc, &cmd, 3);
	dev_info(&msm_host->pdev->dev,
		 "NX510J: CMD1 -> %d resp=0x%08x\n", err, cmd.resp[0]);
	mmc_release_host(mmc);
	mmc_detect_change(mmc, 0);
}

static struct sdhci_ops sdhci_msm_ops = {
	.platform_execute_tuning = sdhci_msm_execute_tuning,
	.reset = sdhci_msm_reset,
	.set_clock = sdhci_msm_set_clock,
	.set_bus_width = sdhci_set_bus_width,
	.set_uhs_signaling = sdhci_set_uhs_signaling,
	.set_power = sdhci_msm_set_power,
};

/*
 * MSM8994 GCC SDCC clocks (CAF clock-gcc-8994 not in COMMON_CLK Image).
 * Phys base 0xfc400000. Force XO@19.2MHz on apps RCG + enable AHB/apps CBCR.
 */
#define NX510J_GCC_BASE			0xfc400000
#define NX510J_GCC_MAP_SIZE		0x2000
#define NX510J_GPLL0_MODE		0x0000
#define NX510J_SDCC1_APPS_CBCR		0x04C4
#define NX510J_SDCC1_AHB_CBCR		0x04C8
#define NX510J_SDCC1_APPS_CMD_RCGR	0x04D0
#define NX510J_SDCC1_APPS_CFG_RCGR	0x04D4
#define NX510J_SDCC2_APPS_CBCR		0x0504
#define NX510J_SDCC2_AHB_CBCR		0x0508
#define NX510J_SDCC2_APPS_CMD_RCGR	0x0510
#define NX510J_SDCC2_APPS_CFG_RCGR	0x0514
#define NX510J_GCC_CBCR_CLK_ENABLE	BIT(0)
#define NX510J_GCC_CBCR_CLK_OFF		BIT(31)
#define NX510J_RCG_CMD_ROOT_EN		BIT(1)
#define NX510J_RCG_CMD_UPDATE		BIT(0)
/* CFG: src=XO (0), div=1 → FIXDIV(1)=1 in [4:0] */
#define NX510J_RCG_CFG_XO_DIV1		0x00000001

static void sdhci_msm_nx510j_enable_gcc_sdcc(struct platform_device *pdev)
{
	void __iomem *gcc;
	resource_size_t start = 0;
	struct resource *res;
	u32 apps_off = NX510J_SDCC1_APPS_CBCR;
	u32 ahb_off = NX510J_SDCC1_AHB_CBCR;
	u32 cmd_off = NX510J_SDCC1_APPS_CMD_RCGR;
	u32 cfg_off = NX510J_SDCC1_APPS_CFG_RCGR;
	u32 apps, ahb, cmd, cfg, gpll0;
	int i;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (res)
		start = res->start;

	if (start == 0xf98a4900) {
		apps_off = NX510J_SDCC2_APPS_CBCR;
		ahb_off = NX510J_SDCC2_AHB_CBCR;
		cmd_off = NX510J_SDCC2_APPS_CMD_RCGR;
		cfg_off = NX510J_SDCC2_APPS_CFG_RCGR;
	}

	gcc = ioremap(NX510J_GCC_BASE, NX510J_GCC_MAP_SIZE);
	if (!gcc) {
		dev_warn(&pdev->dev, "NX510J: cannot map GCC for SDCC clocks\n");
		return;
	}

	gpll0 = readl_relaxed(gcc + NX510J_GPLL0_MODE);
	cmd = readl_relaxed(gcc + cmd_off);
	cfg = readl_relaxed(gcc + cfg_off);
	apps = readl_relaxed(gcc + apps_off);
	ahb = readl_relaxed(gcc + ahb_off);
	dev_info(&pdev->dev,
		 "NX510J: GCC pre gpll0=0x%08x cmd=0x%08x cfg=0x%08x apps=0x%08x ahb=0x%08x\n",
		 gpll0, cmd, cfg, apps, ahb);

	/*
	 * If bootloader already left apps CBCR running, do NOT touch RCG
	 * (v35 forced XO while HC still in HS400 → inhibit forever).
	 * Only force XO+UPDATE when branch is off.
	 */
	if (apps & NX510J_GCC_CBCR_CLK_OFF) {
		writel_relaxed(NX510J_RCG_CFG_XO_DIV1, gcc + cfg_off);
		wmb();
		writel_relaxed(NX510J_RCG_CMD_ROOT_EN | NX510J_RCG_CMD_UPDATE,
			       gcc + cmd_off);
		wmb();
		for (i = 0; i < 500; i++) {
			if (!(readl_relaxed(gcc + cmd_off) & NX510J_RCG_CMD_UPDATE))
				break;
			udelay(1);
		}
		dev_info(&pdev->dev, "NX510J: forced apps RCG to XO/1\n");
	} else {
		/* Ensure root enabled if CBCR already on */
		if (!(cmd & NX510J_RCG_CMD_ROOT_EN)) {
			writel_relaxed(cmd | NX510J_RCG_CMD_ROOT_EN, gcc + cmd_off);
			wmb();
		}
		dev_info(&pdev->dev, "NX510J: keep bootloader RCG cfg=0x%08x\n", cfg);
	}

	writel_relaxed(readl_relaxed(gcc + apps_off) | NX510J_GCC_CBCR_CLK_ENABLE,
		       gcc + apps_off);
	writel_relaxed(readl_relaxed(gcc + ahb_off) | NX510J_GCC_CBCR_CLK_ENABLE,
		       gcc + ahb_off);
	wmb();
	for (i = 0; i < 500; i++) {
		apps = readl_relaxed(gcc + apps_off);
		ahb = readl_relaxed(gcc + ahb_off);
		if (!(apps & NX510J_GCC_CBCR_CLK_OFF) &&
		    !(ahb & NX510J_GCC_CBCR_CLK_OFF))
			break;
		udelay(1);
	}

	dev_info(&pdev->dev,
		 "NX510J: GCC post cmd=0x%08x cfg=0x%08x apps=0x%08x ahb=0x%08x gpll4=0x%08x apcs=0x%08x (base 0x%lx wait=%d)\n",
		 readl_relaxed(gcc + cmd_off),
		 readl_relaxed(gcc + cfg_off),
		 apps, ahb,
		 readl_relaxed(gcc + 0x1DC0),
		 readl_relaxed(gcc + 0x1480),
		 (unsigned long)start, i);
	iounmap(gcc);
}

/* Stock MSM8994 DT uses qcom,* property names instead of generic MMC ones. */
static void sdhci_msm_nx510j_parse_qcom_props(struct platform_device *pdev,
					      struct mmc_host *mmc)
{
	struct device_node *np = pdev->dev.of_node;
	u32 bus_width = 0;

	if (!np)
		return;

	if (!of_property_read_u32(np, "qcom,bus-width", &bus_width)) {
		if (bus_width >= 8)
			mmc->caps |= MMC_CAP_8_BIT_DATA;
		if (bus_width >= 4)
			mmc->caps |= MMC_CAP_4_BIT_DATA;
		dev_info(&pdev->dev, "NX510J: qcom,bus-width=%u\n", bus_width);
	}

	if (of_get_property(np, "qcom,nonremovable", NULL) ||
	    of_property_read_bool(np, "non-removable")) {
		mmc->caps |= MMC_CAP_NONREMOVABLE;
		dev_info(&pdev->dev, "NX510J: non-removable eMMC/SD slot\n");
	}

	/* Prefer polling if no CD and removable — still enumerate cards. */
	if (!(mmc->caps & MMC_CAP_NONREMOVABLE))
		mmc->caps |= MMC_CAP_NEEDS_POLL;
}

static int sdhci_msm_probe(struct platform_device *pdev)
{
	struct sdhci_host *host;
	struct sdhci_pltfm_host *pltfm_host;
	struct sdhci_msm_host *msm_host;
	struct resource *core_memres;
	int ret;
	u16 host_version, core_minor;
	u32 core_version, caps;
	u8 core_major;

	dev_info(&pdev->dev, "NX510J: sdhci-msm probe start (%s)\n",
		 pdev->name);

	msm_host = devm_kzalloc(&pdev->dev, sizeof(*msm_host), GFP_KERNEL);
	if (!msm_host)
		return -ENOMEM;

	msm_host->sdhci_msm_pdata.ops = &sdhci_msm_ops;
	host = sdhci_pltfm_init(pdev, &msm_host->sdhci_msm_pdata, 0);
	if (IS_ERR(host)) {
		dev_err(&pdev->dev, "NX510J: sdhci_pltfm_init failed %ld\n",
			PTR_ERR(host));
		return PTR_ERR(host);
	}

	pltfm_host = sdhci_priv(host);
	pltfm_host->priv = msm_host;
	msm_host->mmc = host->mmc;
	msm_host->pdev = pdev;

	ret = mmc_of_parse(host->mmc);
	if (ret) {
		dev_err(&pdev->dev, "NX510J: mmc_of_parse failed %d\n", ret);
		goto pltfm_free;
	}

	sdhci_msm_nx510j_parse_qcom_props(pdev, host->mmc);
	sdhci_get_of_property(pdev);

	/* Setup SDCC bus voter clock (optional). */
	msm_host->bus_clk = devm_clk_get(&pdev->dev, "bus");
	if (IS_ERR(msm_host->bus_clk))
		msm_host->bus_clk = devm_clk_get(&pdev->dev, "bus_clk");
	if (!IS_ERR(msm_host->bus_clk)) {
		/* Vote for max. clk rate for max. performance */
		ret = clk_set_rate(msm_host->bus_clk, INT_MAX);
		if (ret)
			goto pltfm_free;
		ret = clk_prepare_enable(msm_host->bus_clk);
		if (ret)
			goto pltfm_free;
	} else {
		msm_host->bus_clk = NULL;
	}

	/*
	 * Clocks: mainline DT uses "iface"/"core"; stock MSM8994 uses
	 * "iface_clk"/"core_clk". If the clock provider is missing (CAF GCC
	 * not yet bridged to COMMON_CLK), fall back to bootloader-left-on
	 * clocks + direct GCC CBCR ungate so eMMC can still probe.
	 */
	msm_host->pclk = devm_clk_get(&pdev->dev, "iface");
	if (IS_ERR(msm_host->pclk))
		msm_host->pclk = devm_clk_get(&pdev->dev, "iface_clk");
	if (IS_ERR(msm_host->pclk)) {
		dev_warn(&pdev->dev,
			 "iface clk missing (%ld), using bootloader clocks\n",
			 PTR_ERR(msm_host->pclk));
		msm_host->pclk = NULL;
	} else {
		ret = clk_prepare_enable(msm_host->pclk);
		if (ret)
			goto bus_clk_disable;
	}

	msm_host->clk = devm_clk_get(&pdev->dev, "core");
	if (IS_ERR(msm_host->clk))
		msm_host->clk = devm_clk_get(&pdev->dev, "core_clk");
	if (IS_ERR(msm_host->clk)) {
		dev_warn(&pdev->dev,
			 "core clk missing (%ld), using bootloader clocks\n",
			 PTR_ERR(msm_host->clk));
		msm_host->clk = NULL;
	} else {
		ret = clk_set_rate(msm_host->clk, INT_MAX);
		if (ret)
			dev_warn(&pdev->dev, "core clock boost failed\n");
		ret = clk_prepare_enable(msm_host->clk);
		if (ret)
			goto pclk_disable;
	}

	/*
	 * Always ungate GCC SDCC CBCR before touching HC registers. When
	 * COMMON_CLK is absent, also enter bl_clock_mode: keep bootloader
	 * HC state (skip CORE_SW_RST + SDHCI soft-reset).
	 */
	if (!msm_host->clk || !msm_host->pclk) {
		msm_host->bl_clock_mode = true;
		sdhci_msm_nx510j_enable_gcc_sdcc(pdev);
		/*
		 * BL RCG cfg 0x501 ≈ GPLL4 path ~384MHz on 8994 SDCC1.
		 * Wrong max_clk makes identify divider far off.
		 */
		host->max_clk = 384000000;
		host->mmc->f_max = 200000000;
		host->mmc->f_min = 400000;
		dev_info(&pdev->dev, "NX510J: bl_clock_mode enabled max_clk=%u\n",
			 host->max_clk);
	}

	msm_host->pdev = pdev;
	ret = sdhci_msm_nx510j_vreg_init(msm_host);
	if (ret == -EPROBE_DEFER) {
		/* RPM regulator not up yet — retry from detect_work */
		dev_info(&pdev->dev,
			 "NX510J: vreg defer (retry in detect_work)\n");
	} else if (ret) {
		dev_warn(&pdev->dev,
			 "NX510J: vreg init %d (continue without PMIC cycle)\n",
			 ret);
	}

	core_memres = platform_get_resource_byname(pdev, IORESOURCE_MEM,
						   "core_mem");
	if (!core_memres)
		core_memres = platform_get_resource(pdev, IORESOURCE_MEM, 1);
	if (!core_memres) {
		dev_err(&pdev->dev, "NX510J: no core_mem resource\n");
		ret = -EINVAL;
		goto clk_disable;
	}
	msm_host->core_mem = devm_ioremap_resource(&pdev->dev, core_memres);

	if (IS_ERR(msm_host->core_mem)) {
		dev_err(&pdev->dev, "Failed to remap registers\n");
		ret = PTR_ERR(msm_host->core_mem);
		goto clk_disable;
	}

	/* With vregs: full CORE_SW_RST like 3.11. Without: keep BL power. */
	if (msm_host->vregs_ok) {
		int t;

		writel_relaxed(0, msm_host->core_mem + CORE_HC_MODE);
		writel_relaxed(readl_relaxed(msm_host->core_mem + CORE_POWER) |
			       CORE_SW_RST, msm_host->core_mem + CORE_POWER);
		for (t = 0; t < 100; t++) {
			if (!(readl_relaxed(msm_host->core_mem + CORE_POWER) &
			      CORE_SW_RST))
				break;
			udelay(10);
		}
		dev_info(&pdev->dev,
			 "NX510J: CORE_SW_RST done power=0x%08x wait=%d\n",
			 readl_relaxed(msm_host->core_mem + CORE_POWER), t);
	} else {
		dev_info(&pdev->dev,
			 "NX510J: keep power=0x%08x (no vreg, no CORE_SW_RST)\n",
			 readl_relaxed(msm_host->core_mem + CORE_POWER));
	}
	/* HC_MODE: clear, then set EN + FF_CLK_SW_RST_DIS (3.11 sequence) */
	writel_relaxed(0, msm_host->core_mem + CORE_HC_MODE);
	wmb();
	writel_relaxed(HC_MODE_EN | FF_CLK_SW_RST_DIS,
		       msm_host->core_mem + CORE_HC_MODE);

	/* I/O pad power switch (required for SDC pads on MSM8994) */
	writel_relaxed(readl_relaxed(host->ioaddr + CORE_VENDOR_SPEC) |
		       CORE_IO_PAD_PWR_SWITCH_EN,
		       host->ioaddr + CORE_VENDOR_SPEC);

	/* Drain leftover pwrctl from bootloader / prior reset attempts */
	sdhci_msm_nx510j_ack_pwrctl(msm_host);
	dev_info(&pdev->dev,
		 "NX510J: pwrctl status=0x%02x ctl=0x%02x mask=0x%02x\n",
		 readb_relaxed(msm_host->core_mem + CORE_PWRCTL_STATUS),
		 readb_relaxed(msm_host->core_mem + CORE_PWRCTL_CTL),
		 readb_relaxed(msm_host->core_mem + CORE_PWRCTL_MASK));

	/* Disable HC clock powersave that can gate MCLK mid-command. */
	writel_relaxed(readl_relaxed(host->ioaddr + CORE_VENDOR_SPEC) &
		       ~CORE_CLK_PWRSAVE, host->ioaddr + CORE_VENDOR_SPEC);

	host->quirks |= SDHCI_QUIRK_BROKEN_CARD_DETECTION;
	host->quirks |= SDHCI_QUIRK_SINGLE_POWER_WRITE;
	/* ADMA may need iommu/smmu not up yet — use SDMA/PIO for bring-up */
	host->quirks |= SDHCI_QUIRK_BROKEN_ADMA;
	host->quirks |= SDHCI_QUIRK_BROKEN_ADMA_ZEROLEN_DESC;

	msm_host->pwr_irq = platform_get_irq_byname(pdev, "pwr_irq");
	if (msm_host->pwr_irq < 0)
		msm_host->pwr_irq = platform_get_irq(pdev, 1);
	if (msm_host->pwr_irq >= 0) {
		ret = devm_request_threaded_irq(&pdev->dev, msm_host->pwr_irq,
						NULL, sdhci_msm_pwr_irq,
						IRQF_ONESHOT,
						dev_name(&pdev->dev), host);
		if (ret)
			dev_warn(&pdev->dev,
				 "NX510J: pwr_irq request failed %d\n", ret);
		else
			dev_info(&pdev->dev, "NX510J: pwr_irq=%d ok\n",
				 msm_host->pwr_irq);
	} else {
		dev_warn(&pdev->dev, "NX510J: no pwr_irq (%d)\n",
			 msm_host->pwr_irq);
	}

	host_version = readw_relaxed((host->ioaddr + SDHCI_HOST_VERSION));
	dev_info(&pdev->dev, "Host Version: 0x%x Vendor Version 0x%x\n",
		host_version, ((host_version & SDHCI_VENDOR_VER_MASK) >>
			       SDHCI_VENDOR_VER_SHIFT));

	core_version = readl_relaxed(msm_host->core_mem + CORE_MCI_VERSION);
	core_major = (core_version & CORE_VERSION_MAJOR_MASK) >>
		      CORE_VERSION_MAJOR_SHIFT;
	core_minor = core_version & CORE_VERSION_MINOR_MASK;
	dev_info(&pdev->dev, "MCI Version: 0x%08x, major: 0x%04x, minor: 0x%02x\n",
		core_version, core_major, core_minor);

	/*
	 * Support for some capabilities is not advertised by newer
	 * controller versions and must be explicitly enabled.
	 */
	if (core_major >= 1 && core_minor != 0x11 && core_minor != 0x12) {
		caps = readl_relaxed(host->ioaddr + SDHCI_CAPABILITIES);
		caps |= SDHCI_CAN_VDD_300 | SDHCI_CAN_DO_8BIT;
		writel_relaxed(caps, host->ioaddr +
			       CORE_VENDOR_SPEC_CAPABILITIES0);
	}

	/*
	 * sdhci_init() issues RESET_ALL before set_clock(). Soft-reset needs
	 * the SDHCI internal clock running — enable it first in bl_clock_mode.
	 */
	if (msm_host->bl_clock_mode) {
		u16 clk;
		int t;

		sdhci_writew(host, SDHCI_CLOCK_INT_EN, SDHCI_CLOCK_CONTROL);
		for (t = 0; t < 20; t++) {
			clk = sdhci_readw(host, SDHCI_CLOCK_CONTROL);
			if (clk & SDHCI_CLOCK_INT_STABLE)
				break;
			mdelay(1);
		}
		sdhci_writew(host, SDHCI_CLOCK_INT_EN | SDHCI_CLOCK_CARD_EN,
			     SDHCI_CLOCK_CONTROL);
		dev_info(&pdev->dev,
			 "NX510J: pre-enable SDHCI clk ctrl=0x%04x stable_wait=%d\n",
			 sdhci_readw(host, SDHCI_CLOCK_CONTROL), t);
	}

	/*
	 * No vmmc/vqmmc → ocr_avail stays 0 → "Invalid vdd 0x0" and rescan
	 * never issues a real command. Pin a valid 3.3V OCR window up front.
	 */
	if (!host->mmc->ocr_avail)
		host->mmc->ocr_avail = MMC_VDD_32_33 | MMC_VDD_33_34;
	host->mmc->ocr_avail_mmc = host->mmc->ocr_avail;
	host->mmc->caps |= MMC_CAP_MMC_HIGHSPEED;
	host->mmc->caps2 |= MMC_CAP2_HS400_1_8V | MMC_CAP2_HS200_1_8V_SDR;

	ret = sdhci_add_host(host);
	if (ret) {
		dev_err(&pdev->dev, "NX510J: sdhci_add_host failed %d\n", ret);
		goto clk_disable;
	}

	dev_info(&pdev->dev,
		 "NX510J: probe OK caps=0x%08x ocr=0x%x present=0x%08x pwr=0x%02x clk=0x%04x mci=0x%08x\n",
		 host->mmc->caps, host->mmc->ocr_avail,
		 sdhci_readl(host, SDHCI_PRESENT_STATE),
		 sdhci_readb(host, SDHCI_POWER_CONTROL),
		 sdhci_readw(host, SDHCI_CLOCK_CONTROL),
		 readl_relaxed(msm_host->core_mem + CORE_POWER));

	msm_host->host = host;
	INIT_DELAYED_WORK(&msm_host->detect_work, sdhci_msm_nx510j_detect_work);
	schedule_delayed_work(&msm_host->detect_work, msecs_to_jiffies(1500));
	return 0;

clk_disable:
	if (msm_host->clk)
		clk_disable_unprepare(msm_host->clk);
pclk_disable:
	if (msm_host->pclk)
		clk_disable_unprepare(msm_host->pclk);
bus_clk_disable:
	if (msm_host->bus_clk)
		clk_disable_unprepare(msm_host->bus_clk);
pltfm_free:
	sdhci_pltfm_free(pdev);
	return ret;
}

static int sdhci_msm_remove(struct platform_device *pdev)
{
	struct sdhci_host *host = platform_get_drvdata(pdev);
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_msm_host *msm_host = pltfm_host->priv;
	int dead = (readl_relaxed(host->ioaddr + SDHCI_INT_STATUS) ==
		    0xffffffff);

	sdhci_remove_host(host, dead);
	sdhci_pltfm_free(pdev);
	if (msm_host->clk)
		clk_disable_unprepare(msm_host->clk);
	if (msm_host->pclk)
		clk_disable_unprepare(msm_host->pclk);
	if (msm_host->bus_clk)
		clk_disable_unprepare(msm_host->bus_clk);
	return 0;
}

static struct platform_driver sdhci_msm_driver = {
	.probe = sdhci_msm_probe,
	.remove = sdhci_msm_remove,
	.driver = {
		   .name = "sdhci_msm",
		   .of_match_table = sdhci_msm_dt_match,
	},
};

module_platform_driver(sdhci_msm_driver);

/*
 * Bootloader DT has pinctrl-0/1 on sdhci nodes, but PINCTRL_MSM_TLMM is not
 * in this bring-up Image. Without a pin controller, pinctrl_bind_pins()
 * returns -EPROBE_DEFER forever and sdhci never probes. Bootloader already
 * configured eMMC pins — strip the properties before of_platform devices
 * probe so we can proceed with optional clocks + GCC CBCR.
 */
static int __init sdhci_msm_nx510j_strip_pinctrl(void)
{
	struct device_node *np;

	for_each_compatible_node(np, NULL, "qcom,sdhci-msm") {
		struct property *prop;

		prop = of_find_property(np, "pinctrl-0", NULL);
		if (prop)
			of_remove_property(np, prop);
		prop = of_find_property(np, "pinctrl-1", NULL);
		if (prop)
			of_remove_property(np, prop);
		prop = of_find_property(np, "pinctrl-names", NULL);
		if (prop)
			of_remove_property(np, prop);
		pr_info("NX510J: stripped pinctrl props from %s\n",
			np->full_name);
	}
	for_each_compatible_node(np, NULL, "qcom,sdhci-msm-v4") {
		struct property *prop;

		prop = of_find_property(np, "pinctrl-0", NULL);
		if (prop)
			of_remove_property(np, prop);
		prop = of_find_property(np, "pinctrl-1", NULL);
		if (prop)
			of_remove_property(np, prop);
		prop = of_find_property(np, "pinctrl-names", NULL);
		if (prop)
			of_remove_property(np, prop);
	}
	return 0;
}
pure_initcall(sdhci_msm_nx510j_strip_pinctrl);

MODULE_DESCRIPTION("Qualcomm Secure Digital Host Controller Interface driver");
MODULE_LICENSE("GPL v2");
