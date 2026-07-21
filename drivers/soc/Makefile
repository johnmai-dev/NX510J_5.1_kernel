#
# Makefile for the Linux Kernel SOC specific device drivers.
#

obj-$(CONFIG_SOC_BRCMSTB)	+= brcmstb/
obj-$(CONFIG_MACH_DOVE)		+= dove/
obj-$(CONFIG_ARCH_MEDIATEK)	+= mediatek/
obj-$(CONFIG_ARCH_QCOM)		+= qcom/
# MSM8994 CAF uses ARCH_MSM (not ARCH_QCOM); link only the RPM/SMD/SMEM
# client chain needed by regulator/rpm-smd-regulator (eMMC VDD rails).
obj-$(CONFIG_MSM_SMEM)		+= qcom/smem.o qcom/smem_debug.o
obj-$(CONFIG_MSM_SUBSYSTEM_RESTART) += qcom/subsystem_notif.o qcom/subsystem_restart.o qcom/ramdump.o qcom/sysmon.o qcom/sysmon-qmi.o
obj-$(CONFIG_MSM_SMD)		+= qcom/smd.o qcom/smd_debug.o qcom/smd_private.o qcom/smd_init_dt.o qcom/smsm_debug.o
obj-$(CONFIG_MSM_RPM_SMD)	+= qcom/rpm-smd.o
obj-$(CONFIG_MSM_SCM)		+= qcom/scm.o qcom/scm-boot.o qcom/scm-mpu.o
ifdef CONFIG_DEBUG_FS
obj-$(CONFIG_MSM_RPM_SMD)	+= qcom/rpm-smd-debug.o
endif
obj-$(CONFIG_ARCH_ROCKCHIP)		+= rockchip/
obj-$(CONFIG_ARCH_SUNXI)	+= sunxi/
obj-$(CONFIG_ARCH_TEGRA)	+= tegra/
obj-$(CONFIG_SOC_TI)		+= ti/
obj-$(CONFIG_PLAT_VERSATILE)	+= versatile/
obj-$(CONFIG_MSM_MPM_OF)	+= qcom/mpm-of.o
