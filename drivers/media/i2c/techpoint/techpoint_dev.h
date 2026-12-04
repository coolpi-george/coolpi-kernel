/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Techpoint Dev Driver
 *
 * Copyright (C) 2023 Rockchip Electronics Co., Ltd.
 */

#ifndef _TECHPOINT_DEV_H
#define _TECHPOINT_DEV_H

#include "techpoint_common.h"

struct regval {
	u8 addr;
	u8 val;
};

int techpoint_write_reg(struct i2c_client *client, u8 reg, u8 val);
int techpoint_read_reg(struct i2c_client *client, u8 reg, u8 *val);
int techpoint_write_array(struct i2c_client *client,
			  const struct regval *regs, int size);

void __techpoint_get_vc_fmt_inf(struct techpoint *techpoint,
				struct rkmodule_vc_fmt_info *inf);
void techpoint_get_vc_fmt_inf(struct techpoint *techpoint,
			      struct rkmodule_vc_fmt_info *inf);
void techpoint_get_vc_hotplug_inf(struct techpoint *techpoint,
				  struct rkmodule_vc_hotplug_info *inf);
void techpoint_set_quick_stream(struct techpoint *techpoint, u32 stream);

int techpoint_initialize_devices(struct techpoint *techpoint);
int techpoint_detect_video_mode(struct techpoint *techpoint);
/*
 * 只有输入真有 CVBS 信号时，把通道按 PAL 候选配置后 0x03[2:0] 才会
 * 变成 TP9950_CVSTD_SD(6)；空载通道会停在 OTHER 或自由跑的数字制式。
 * 返回 1=有 SD 信号，0=无，<0=I2C 出错（判定未知）。
 */
int techpoint_detect_sd_signal(struct techpoint *techpoint);
/* 读 TP9950 的 0x01/0x03 原始值（诊断用，内部加 reg_sem） */
void techpoint_get_input_status_raw(struct techpoint *techpoint, u8 *st,
				    u8 *fmt);

/*
 * 候选制式快照：按 PAL / 720P25 / 1080P25 三个候选分别配置芯片，各采样
 * 4 次 0x03 和 1 次 0x01。真输入制式稳定、空载会抖动或给出别的码值，
 * 具体的"有/无信号"判据放在用户态，便于不改内核反复调阈值。
 */
struct tp9950_probe_sample {
	u8 fmt[4];
	u8 st;
};

void techpoint_fast_boot(struct techpoint *techpoint);
int techpoint_probe_candidates(struct techpoint *techpoint,
			       struct tp9950_probe_sample *sd,
			       struct tp9950_probe_sample *p720,
			       struct tp9950_probe_sample *p1080);
int techpoint_start_video_stream(struct techpoint *techpoint);
int techpoint_stop_video_stream(struct techpoint *techpoint);

#endif // _TECHPOINT_DEV_H
