
#
# Generic Hardware Spinlock framework
obj-$(CONFIG_HSEM_U8500)		+= u8500_hsem.o
obj-$(CONFIG_HWSPINLOCK)		+= hwspinlock_core.o
obj-$(CONFIG_HWSPINLOCK_OMAP)		+= omap_hwspinlock.o
obj-$(CONFIG_HWSPINLOCK_QCOM)		+= qcom_hwspinlock.o
obj-$(CONFIG_HWSPINLOCK_SIRF)		+= sirf_hwspinlock.o
obj-$(CONFIG_REMOTE_SPINLOCK_MSM)	+= msm_remote_spinlock.o
# Real smem (soc/qcom/smem.o) supersedes the stub when MSM_SMEM is linked.
ifneq ($(CONFIG_MSM_SMEM),y)
obj-$(CONFIG_REMOTE_SPINLOCK_MSM) += smem_stub.o
endif
