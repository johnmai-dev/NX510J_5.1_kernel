<<<<<<<< HEAD:arch/arm/mach-msm/test-lpm.h
/* Copyright (c) 2012, The Linux Foundation. All rights reserved.
========
/*
 * Copyright (C) 2012,2013 - ARM Ltd
 * Author: Marc Zyngier <marc.zyngier@arm.com>
>>>>>>>> upstream-v3.11:arch/arm64/include/asm/kvm_psci.h
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
<<<<<<<< HEAD:arch/arm/mach-msm/test-lpm.h
 */

#ifndef __ARCH_ARM_MACH_MSM_TEST_LPM_H
#define __ARCH_ARM_MACH_MSM_TEST_LPM_H

struct lpm_test_platform_data {
	struct msm_rpmrs_level *msm_lpm_test_levels;
	int msm_lpm_test_level_count;
	bool use_qtimer;
};
#endif
========
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef __ARM64_KVM_PSCI_H__
#define __ARM64_KVM_PSCI_H__

bool kvm_psci_call(struct kvm_vcpu *vcpu);

#endif /* __ARM64_KVM_PSCI_H__ */
>>>>>>>> upstream-v3.11:arch/arm64/include/asm/kvm_psci.h
