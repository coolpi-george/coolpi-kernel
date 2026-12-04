// SPDX-License-Identifier: GPL-2.0
/*
 * techpoint dev driver
 *
 * Copyright (C) 2023 Rockchip Electronics Co., Ltd.
 *
 * V0.0X01.0X00 first version.
 */

#include "techpoint_dev.h"
#include "techpoint_tp9930.h"
#include "techpoint_tp9950.h"
#include "techpoint_tp2855.h"
#include "techpoint_tp2815.h"
#include "techpoint_tp9951.h"

static DEFINE_MUTEX(reg_sem);

int techpoint_write_reg(struct i2c_client *client, u8 reg, u8 val)
{
	struct i2c_msg msg;
	u8 buf[2];
	int ret;

	buf[0] = reg & 0xFF;
	buf[1] = val;

	msg.addr = client->addr;
	msg.flags = client->flags;
	msg.buf = buf;
	msg.len = sizeof(buf);

	ret = i2c_transfer(client->adapter, &msg, 1);
	if (ret >= 0) {
		usleep_range(300, 400);
		return 0;
	}

	dev_err(&client->dev,
		"techpoint write reg(0x%x val:0x%x) failed !\n", reg, val);

	return ret;
}

int techpoint_write_array(struct i2c_client *client,
			  const struct regval *regs, int size)
{
	int i, ret = 0;

	i = 0;

	while (i < size) {
		ret = techpoint_write_reg(client, regs[i].addr, regs[i].val);
		if (ret) {
			dev_err(&client->dev, "%s failed !\n", __func__);
			break;
		}
		i++;
	}

	return ret;
}

int techpoint_read_reg(struct i2c_client *client, u8 reg, u8 *val)
{
	struct i2c_msg msg[2];
	u8 buf[1];
	int ret;

	buf[0] = reg & 0xFF;

	msg[0].addr = client->addr;
	msg[0].flags = client->flags;
	msg[0].buf = buf;
	msg[0].len = sizeof(buf);

	msg[1].addr = client->addr;
	msg[1].flags = client->flags | I2C_M_RD;
	msg[1].buf = buf;
	msg[1].len = 1;

	ret = i2c_transfer(client->adapter, msg, 2);
	if (ret >= 0) {
		*val = buf[0];
		return 0;
	}

	dev_err(&client->dev, "techpoint read reg(0x%x) failed !\n", reg);

	return ret;
}

static int check_chip_id(struct techpoint *techpoint)
{
	struct i2c_client *client = techpoint->client;
	struct device *dev = &client->dev;
	unsigned char chip_id_h = 0xFF, chip_id_l = 0xFF;

	techpoint_read_reg(client, CHIP_ID_H_REG, &chip_id_h);
	techpoint_read_reg(client, CHIP_ID_L_REG, &chip_id_l);
	dev_err(dev, "chip_id_h:0x%2x chip_id_l:0x%2x\n", chip_id_h, chip_id_l);
	if (chip_id_h == TP9930_CHIP_ID_H_VALUE &&
	    chip_id_l == TP9930_CHIP_ID_L_VALUE) {		//tp2832
		dev_info(&client->dev,
			 "techpoint check chip id CHIP_TP9930 !\n");
		techpoint->chip_id = CHIP_TP9930;
		techpoint->input_type = TECHPOINT_DVP_BT1120;
		return 0;
	} else if (chip_id_h == TP2855_CHIP_ID_H_VALUE &&
		   chip_id_l == TP2855_CHIP_ID_L_VALUE) {	//tp2855
		dev_info(&client->dev,
			 "techpoint check chip id CHIP_TP2855 !\n");
		techpoint->chip_id = CHIP_TP2855;
		techpoint->input_type = TECHPOINT_MIPI;
		return 0;
	} else if (chip_id_h == TP2815_CHIP_ID_H_VALUE &&
		   chip_id_l == TP2815_CHIP_ID_L_VALUE) {	//tp2815
		dev_info(&client->dev,
			 "techpoint check chip id CHIP_TP2815 !\n");
		techpoint->chip_id = CHIP_TP2855;
		techpoint->input_type = TECHPOINT_MIPI;
		return 0;
	} else if (chip_id_h == TP9950_CHIP_ID_H_VALUE &&
		   chip_id_l == TP9950_CHIP_ID_L_VALUE) {	//tp2850
		dev_info(&client->dev,
			 "techpoint check chip id CHIP_TP9950 !\n");
		techpoint->chip_id = CHIP_TP9950;
		techpoint->input_type = TECHPOINT_MIPI;
		return 0;
	} else if (chip_id_h == TP9951_CHIP_ID_H_VALUE &&
		   chip_id_l == TP9951_CHIP_ID_L_VALUE) {	//tp2860
		dev_info(&client->dev,
			 "techpoint check chip id CHIP_TP9951 !\n");
		techpoint->chip_id = CHIP_TP9951;
		techpoint->input_type = TECHPOINT_MIPI;
		return 0;
	}

	dev_info(&client->dev, "techpoint check chip id failed !\n");
	return -1;
}

int techpoint_initialize_devices(struct techpoint *techpoint)
{
	if (check_chip_id(techpoint))
		return -1;

	if (techpoint->chip_id == CHIP_TP9930)
		tp9930_initialize(techpoint);
	else if (techpoint->chip_id == CHIP_TP2855)
		tp2855_initialize(techpoint);
	else if (techpoint->chip_id == CHIP_TP9950)
		tp9950_initialize(techpoint);
	else if (techpoint->chip_id == CHIP_TP9951)
		tp9951_initialize(techpoint);

	return 0;
}

static int detect_thread_function(void *data)
{
	struct techpoint *techpoint = (struct techpoint *)data;
	struct i2c_client *client = techpoint->client;
	u8 detect_status = 0, i;
	int need_reset_wait = -1;

	if (techpoint->power_on) {
		mutex_lock(&reg_sem);
		if (techpoint->chip_id == CHIP_TP9930) {
			tp9930_get_all_input_status(techpoint,
						    techpoint->detect_status);
			for (i = 0; i < PAD_MAX; i++)
				tp9930_set_decoder_mode(client, i,
							techpoint->detect_status[i]);
		} else if (techpoint->chip_id == CHIP_TP2855) {
			tp2855_get_all_input_status(techpoint,
						    techpoint->detect_status);
			for (i = 0; i < PAD_MAX; i++)
				tp2855_set_decoder_mode(client, i,
							techpoint->detect_status[i]);
		}
		mutex_unlock(&reg_sem);
		techpoint->do_reset = 0;
	}

	while (!kthread_should_stop()) {
		mutex_lock(&reg_sem);
		if (techpoint->power_on) {
			for (i = 0; i < PAD_MAX; i++) {
				if (techpoint->chip_id == CHIP_TP9930)
					detect_status =
					    tp9930_get_channel_input_status
					    (techpoint, i);
				else if (techpoint->chip_id == CHIP_TP2855)
					detect_status =
					    tp2855_get_channel_input_status
					    (techpoint, i);
				else if (techpoint->chip_id == CHIP_TP9951)
					detect_status =
					    tp9951_get_channel_input_status
					    (techpoint, i);

				if (techpoint->detect_status[i] !=
				    detect_status) {
					if (!detect_status)
						dev_info(&client->dev,
							"detect channel %d video plug out\n",
							i);
					else
						dev_info(&client->dev,
							"detect channel %d video plug in\n",
							i);

					if (techpoint->chip_id == CHIP_TP9930)
						tp9930_set_decoder_mode(client, i, detect_status);
					else if (techpoint->chip_id == CHIP_TP2855)
						tp2855_set_decoder_mode(client, i, detect_status);

					techpoint->detect_status[i] = detect_status;
					need_reset_wait = 5;
				}
			}
			if (need_reset_wait > 0) {
				need_reset_wait--;
			} else if (need_reset_wait == 0) {
				need_reset_wait = -1;
				techpoint->do_reset = 1;
				dev_info(&client->dev,
					"trigger reset time up\n");
			}
		}
		mutex_unlock(&reg_sem);
		set_current_state(TASK_INTERRUPTIBLE);
		schedule_timeout(msecs_to_jiffies(200));
	}
	return 0;
}

static int __maybe_unused detect_thread_start(struct techpoint *techpoint)
{
	int ret = 0;
	struct i2c_client *client = techpoint->client;

	techpoint->detect_thread = kthread_create(detect_thread_function,
						  techpoint,
						  "techpoint_kthread");
	if (IS_ERR(techpoint->detect_thread)) {
		dev_err(&client->dev,
			"kthread_create techpoint_kthread failed\n");
		ret = PTR_ERR(techpoint->detect_thread);
		techpoint->detect_thread = NULL;
		return ret;
	}
	wake_up_process(techpoint->detect_thread);
	return ret;
}

static int __maybe_unused detect_thread_stop(struct techpoint *techpoint)
{
	if (techpoint->detect_thread)
		kthread_stop(techpoint->detect_thread);
	techpoint->detect_thread = NULL;
	return 0;
}

static __maybe_unused int auto_detect_channel_fmt(struct techpoint *techpoint)
{
	int ch = 0;
	enum techpoint_support_reso reso = 0xff;
	struct i2c_client *client = techpoint->client;

	mutex_lock(&reg_sem);

	for (ch = 0; ch < PAD_MAX; ch++) {
		if (techpoint->chip_id == CHIP_TP9930) {
			reso = tp9930_get_channel_reso(client, ch);
			tp9930_set_channel_reso(client, ch, reso);
		} else if (techpoint->chip_id == CHIP_TP2855) {
			reso = tp2855_get_channel_reso(client, ch);
			tp2855_set_channel_reso(client, ch, reso);
		}
	}

	if (techpoint->chip_id == CHIP_TP9950) {
		reso = tp9950_get_channel_reso(client, 0);
		tp9950_set_channel_reso(client, 0, reso);
	}

	if (techpoint->chip_id == CHIP_TP9951) {
		reso = tp9951_get_channel_reso(client, 0);
		tp9951_set_channel_reso(client, 0, reso);
	}

	mutex_unlock(&reg_sem);

	return 0;
}

/*
 * TP9950：寄存器 0x03 只有在对应制式被真正编程进芯片以后才会给出有效值，
 * 冷启动时芯片未编程 → 0x03 恒为 0x0f(OTHER)。所以这里按候选制式依次
 * 编程 → 等锁定 → 回读 0x03，第一个能锁住的制式即为输入真实制式。
 * 返回 0 = 拿到有效制式；-ENOLCK = 扫完所有候选仍锁不住（无信号），
 * 上层据此拒绝起流（"拿不到分辨率就不推流"）。
 */
static int techpoint_mode_from_reso(struct techpoint *techpoint,
				    enum techpoint_support_reso reso)
{
	struct i2c_client *client = techpoint->client;
	int i, w, h;

	switch (reso) {
	case TECHPOINT_S_RESO_PAL:
		/* PAL 576i：每场 960x288，隔行整帧 960x576 */
		w = 960; h = 576;
		break;
	case TECHPOINT_S_RESO_NTSC:
		/* NTSC 480i：每场 960x240，隔行整帧 960x480 */
		w = 960; h = 480;
		break;
	case TECHPOINT_S_RESO_1080P_25:
	case TECHPOINT_S_RESO_1080P_30:
		w = 1920; h = 1080;
		break;
	case TECHPOINT_S_RESO_720P_25:
	case TECHPOINT_S_RESO_720P_30:
		w = 1280; h = 720;
		break;
	default:
		return -EINVAL;
	}

	for (i = 0; i < techpoint->video_modes_num; i++) {
		if (techpoint->video_modes[i].width == w &&
		    techpoint->video_modes[i].height == h) {
			techpoint->cur_video_mode = &techpoint->video_modes[i];
			dev_info(&client->dev, "detected std -> %dx%d\n", w, h);
			return 0;
		}
	}

	dev_info(&client->dev,
		 "detected std %dx%d but no matching video mode\n", w, h);
	return -EINVAL;
}

/*
 * 0x03 单次读会闪：刚切完候选配置的瞬间常读到旧值/中间值，导致 AHD 通道
 * 偶尔被判成 SD（pad 落成 960x576，抓 1280x720 直接 not-negotiated）。
 * 这里连采 4 次、要求完全一致才认为可信。
 */
static int tp9950_sample_cvstd(struct i2c_client *client, int ch, u8 *out)
{
	u8 v[4] = { 0, 0, 0, 0 };
	u32 i;

	techpoint_write_reg(client, 0x40, ch);
	for (i = 0; i < ARRAY_SIZE(v); i++) {
		if (i)
			msleep(30);
		if (techpoint_read_reg(client, 0x03, &v[i]))
			return -EIO;
		if (i && v[i] != v[0]) {
			dev_info(&client->dev,
				 "cvstd unstable 0x%02x 0x%02x 0x%02x 0x%02x\n",
				 v[0], v[1], v[2], v[3]);
			return -EAGAIN;
		}
	}

	*out = v[0];
	return 0;
}

int techpoint_detect_video_mode(struct techpoint *techpoint)
{
	struct i2c_client *client = techpoint->client;
	static const enum techpoint_support_reso cands[] = {
		TECHPOINT_S_RESO_PAL,
		TECHPOINT_S_RESO_NTSC,
		TECHPOINT_S_RESO_720P_25,
		TECHPOINT_S_RESO_1080P_25,
	};
	enum techpoint_support_reso reso;
	u32 i;
	int ret;

	if (techpoint->chip_id != CHIP_TP9950)
		return 0;

	techpoint->std_locked = false;

	for (i = 0; i < ARRAY_SIZE(cands); i++) {
		u8 stat = 0, fmt = 0;

		mutex_lock(&reg_sem);
		tp9950_set_channel_reso(client, 0, cands[i]);
		mutex_unlock(&reg_sem);

		msleep(300);

		mutex_lock(&reg_sem);
		techpoint_read_reg(client, 0x01, &stat);
		ret = tp9950_sample_cvstd(client, 0, &fmt);
		if (!ret)
			reso = tp9950_cvstd_to_reso(client, fmt);
		mutex_unlock(&reg_sem);

		if (ret)
			continue;

		dev_info(&client->dev,
			 "probe cand %d: status 0x%02x fmt 0x%02x reso %d\n",
			 cands[i], stat, fmt, reso);

		/*
		 * 0x03 里的 SD 位只说明"是 CVBS/标清输入"，不区分 PAL/NTSC。
		 * 这种情况按当前正在尝试的候选制式算数（PAL 候选 → PAL 模式）。
		 */
		if (reso == TECHPOINT_S_RESO_SD) {
			ret = techpoint_mode_from_reso(techpoint, cands[i]);
			if (!ret) {
				techpoint->std_locked = true;
				dev_info(&client->dev,
					 "input standard locked (SD -> %d)\n", cands[i]);
				return 0;
			}
			continue;
		}

		if (reso == TECHPOINT_S_RESO_NUMS)
			continue;

		ret = techpoint_mode_from_reso(techpoint, reso);
		if (!ret) {
			/*
			 * 0x03 报的是"输入制式"，跟当前压进去的候选配置无关：
			 * AHD 720P25 在 PAL 候选下就已经报 reso=720P25，此时芯片
			 * 实际还停在 PAL 配置上（输出 960 宽），直接按 1280x720 起流
			 * 就会 csi size err。所以必须把检测出来的制式真正下发一次。
			 */
			mutex_lock(&reg_sem);
			tp9950_set_channel_reso(client, 0, reso);
			mutex_unlock(&reg_sem);
			msleep(200);
			techpoint->std_locked = true;
			dev_info(&client->dev, "input standard locked (cfg reso %d)\n",
				 reso);
			return 0;
		}
	}

	dev_info(&client->dev, "no valid input standard on any candidate\n");
	return -ENOLCK;
}

int techpoint_detect_sd_signal(struct techpoint *techpoint)
{
	struct i2c_client *client = techpoint->client;
	u8 fmt = 0;
	int ret;

	if (techpoint->chip_id != CHIP_TP9950)
		return 1;

	mutex_lock(&reg_sem);
	tp9950_set_channel_reso(client, 0, TECHPOINT_S_RESO_PAL);
	mutex_unlock(&reg_sem);

	msleep(300);

	mutex_lock(&reg_sem);
	techpoint_write_reg(client, PAGE_REG, 0);
	ret = techpoint_read_reg(client, 0x03, &fmt);
	mutex_unlock(&reg_sem);

	if (ret < 0) {
		dev_warn(&client->dev, "sd probe read failed: %d\n", ret);
		return ret;
	}

	techpoint->sd_signal = ((fmt & 0x7) == TP9950_CVSTD_SD);
	dev_info(&client->dev, "sd probe: fmt 0x%02x sd %d\n",
		 fmt, techpoint->sd_signal);

	return techpoint->sd_signal ? 1 : 0;
}

void techpoint_get_input_status_raw(struct techpoint *techpoint, u8 *st,
				    u8 *fmt)
{
	struct i2c_client *client = techpoint->client;

	if (!st || !fmt)
		return;

	mutex_lock(&reg_sem);
	techpoint_write_reg(client, PAGE_REG, 0);
	techpoint_read_reg(client, INPUT_STATUS_REG, st);
	techpoint_read_reg(client, 0x03, fmt);
	mutex_unlock(&reg_sem);
}

/*
 * signal_fast 首次读取前的引导：冷启动芯片未被编程，0x03 恒为 0x0f(OTHER)，
 * 有源也读不出来。这里按 PAL 默认配置一次（只写寄存器、不碰 CSI/streaming），
 * 之后 0x03 才会随真实输入变化，用户态就能每秒轮询做实时有源侦测。
 */
void techpoint_fast_boot(struct techpoint *techpoint)
{
	struct i2c_client *client;

	if (!techpoint || techpoint->chip_id != CHIP_TP9950)
		return;
	if (techpoint->fast_booted || techpoint->streaming)
		return;

	client = techpoint->client;
	mutex_lock(&reg_sem);
	tp9950_set_channel_reso(client, 0, TECHPOINT_S_RESO_PAL);
	mutex_unlock(&reg_sem);
	techpoint->fast_booted = true;
	msleep(200);

	dev_info(&client->dev, "fast boot: chip set to PAL default\n");
}

static bool tp9950_probe_matched(const struct tp9950_probe_sample *s,
				 u8 expect_code)
{
	int j;

	for (j = 1; j < 4; j++)
		if (s->fmt[j] != s->fmt[0])
			return false;

	return (s->fmt[0] & 0x7) == expect_code;
}

int techpoint_probe_candidates(struct techpoint *techpoint,
			       struct tp9950_probe_sample *sd,
			       struct tp9950_probe_sample *p720,
			       struct tp9950_probe_sample *p1080)
{
	struct i2c_client *client = techpoint->client;
	static const enum techpoint_support_reso cands[3] = {
		TECHPOINT_S_RESO_PAL,
		TECHPOINT_S_RESO_720P_25,
		TECHPOINT_S_RESO_1080P_25,
	};
	struct tp9950_probe_sample *out[3] = { sd, p720, p1080 };
	int apply;
	int i, j, ret;

	if (techpoint->chip_id != CHIP_TP9950)
		return -EINVAL;

	for (i = 0; i < 3; i++) {
		mutex_lock(&reg_sem);
		tp9950_set_channel_reso(client, 0, cands[i]);
		mutex_unlock(&reg_sem);

		msleep(250);

		for (j = 0; j < 4; j++) {
			mutex_lock(&reg_sem);
			techpoint_write_reg(client, PAGE_REG, 0);
			ret = techpoint_read_reg(client, 0x03, &out[i]->fmt[j]);
			if (j == 0)
				techpoint_read_reg(client, INPUT_STATUS_REG,
						   &out[i]->st);
			mutex_unlock(&reg_sem);

			if (ret < 0) {
				dev_warn(&client->dev,
					 "probe cand %d read failed: %d\n",
					 cands[i], ret);
				return ret;
			}
			msleep(30);
		}
	}

	/*
	 * 采样完芯片停在 1080P_25 配置上，而 cur_video_mode 还是开机默认的 PAL。
	 * 这样用户态带 1280x720 的 caps 在 TRY_FMT 阶段就被拒（not-negotiated），
	 * 根本走不到 s_fmt 的制式检测。所以这里直接把"判出来的制式"写进芯片，
	 * 并把 cur_video_mode 定下来：
	 *   sd 候选采到 SD 码 → PAL 模式；720 候选采到 720P25 → 720 模式；余同。
	 * 全部不匹配 = 无信号，保持芯片回到 PAL 默认配置。
	 */
	apply = -1;
	if (tp9950_probe_matched(sd, TP9950_CVSTD_SD))
		apply = TECHPOINT_S_RESO_PAL;
	else if (tp9950_probe_matched(p720, TP9950_CVSTD_720P_25))
		apply = TECHPOINT_S_RESO_720P_25;
	else if (tp9950_probe_matched(p1080, TP9950_CVSTD_1080P_25))
		apply = TECHPOINT_S_RESO_1080P_25;
	else
		apply = TECHPOINT_S_RESO_PAL;

	mutex_lock(&reg_sem);
	tp9950_set_channel_reso(client, 0, apply);
	mutex_unlock(&reg_sem);
	msleep(200);

	if (!techpoint_mode_from_reso(techpoint, apply)) {
		techpoint->std_locked = (apply != TECHPOINT_S_RESO_PAL) ||
					tp9950_probe_matched(sd, TP9950_CVSTD_SD);
		dev_info(&client->dev, "probe applied %d, mode %dx%d\n", apply,
			 techpoint->cur_video_mode->width,
			 techpoint->cur_video_mode->height);
	}

	return 0;
}

void __techpoint_get_vc_fmt_inf(struct techpoint *techpoint,
				struct rkmodule_vc_fmt_info *inf)
{
	int ch = 0;
	int val = 0;
	enum techpoint_support_reso reso = 0xff;
	struct i2c_client *client = techpoint->client;

	mutex_lock(&reg_sem);

	for (ch = 0; ch < PAD_MAX; ch++) {
		if (techpoint->chip_id == CHIP_TP9930) {
			reso = tp9930_get_channel_reso(client, ch);
			techpoint->cur_video_mode->channel_reso[ch] = reso;
		} else if (techpoint->chip_id == CHIP_TP2855) {
			reso = tp2855_get_channel_reso(client, ch);
			techpoint->cur_video_mode->channel_reso[ch] = reso;
		}
		val = reso;
		switch (val) {
		case TECHPOINT_S_RESO_1080P_30:
			inf->width[ch] = 1920;
			inf->height[ch] = 1080;
			inf->fps[ch] = 30;
			break;
		case TECHPOINT_S_RESO_1080P_25:
			inf->width[ch] = 1920;
			inf->height[ch] = 1080;
			inf->fps[ch] = 25;
			break;
		case TECHPOINT_S_RESO_720P_30:
			inf->width[ch] = 1280;
			inf->height[ch] = 720;
			inf->fps[ch] = 30;
			break;
		case TECHPOINT_S_RESO_720P_25:
			inf->width[ch] = 1280;
			inf->height[ch] = 720;
			inf->fps[ch] = 25;
			break;
		case TECHPOINT_S_RESO_SD:
			inf->width[ch] = 720;
			inf->height[ch] = 560;
			inf->fps[ch] = 25;
			break;
		default:
#if DEF_1080P
			inf->width[ch] = 1920;
			inf->height[ch] = 1080;
			inf->fps[ch] = 25;
#else
			inf->width[ch] = 1280;
			inf->height[ch] = 720;
			inf->fps[ch] = 25;
#endif
			break;
		}
	}

	mutex_unlock(&reg_sem);
}

void techpoint_get_vc_fmt_inf(struct techpoint *techpoint,
			      struct rkmodule_vc_fmt_info *inf)
{
	mutex_lock(&reg_sem);

	if (techpoint->chip_id == CHIP_TP9930)
		tp9930_pll_reset(techpoint->client);

	techpoint_write_array(techpoint->client,
			      techpoint->cur_video_mode->common_reg_list,
			      techpoint->cur_video_mode->common_reg_size);

	if (techpoint->chip_id == CHIP_TP9930)
		tp9930_do_reset_pll(techpoint->client);

	mutex_unlock(&reg_sem);

	__techpoint_get_vc_fmt_inf(techpoint, inf);
}

void techpoint_get_vc_hotplug_inf(struct techpoint *techpoint,
				  struct rkmodule_vc_hotplug_info *inf)
{
	int ch = 0;
	int detect_status = 0;

	memset(inf, 0, sizeof(*inf));

	mutex_lock(&reg_sem);

	for (ch = 0; ch < 4; ch++) {
		if (techpoint->chip_id == CHIP_TP9930)
			detect_status =
			    tp9930_get_channel_input_status(techpoint, ch);
		else if (techpoint->chip_id == CHIP_TP2855)
			detect_status =
			    tp2855_get_channel_input_status(techpoint, ch);

		inf->detect_status |= detect_status << ch;
	}

	mutex_unlock(&reg_sem);
}

void techpoint_set_quick_stream(struct techpoint *techpoint, u32 stream)
{
	if (techpoint->chip_id == CHIP_TP2855)
		tp2855_set_quick_stream(techpoint, stream);
}

int techpoint_start_video_stream(struct techpoint *techpoint)
{
	int ret = 0;
	struct i2c_client *client = techpoint->client;

	mutex_lock(&reg_sem);
	if (techpoint->chip_id == CHIP_TP9930)
		tp9930_pll_reset(techpoint->client);
	mutex_unlock(&reg_sem);

	/*
	 * vendor 的 auto_detect_channel_fmt() 对 TP9950 等于空操作：
	 * 0x03 读不到制式时它会用 reso=OTHER 调 set_channel_reso，等于把芯片
	 * 的制式配置清掉（每次起流都会丢锁）。改成"先真正锁定制式再起流"。
	 */
	if (techpoint->chip_id == CHIP_TP9950) {
		if (techpoint_detect_video_mode(techpoint)) {
			dev_err(&client->dev, "no locked input standard\n");
			return -ENOLCK;
		}
	} else {
		auto_detect_channel_fmt(techpoint);
	}
	ret = techpoint_write_array(techpoint->client,
				    techpoint->cur_video_mode->common_reg_list,
				    techpoint->cur_video_mode->common_reg_size);
	if (ret) {
		dev_err(&client->dev,
			"%s common_reg_list failed", __func__);
		return ret;
	}

	mutex_lock(&reg_sem);
	if (techpoint->chip_id == CHIP_TP9930)
		tp9930_do_reset_pll(techpoint->client);
	mutex_unlock(&reg_sem);

	usleep_range(500 * 1000, 1000 * 1000);

	detect_thread_start(techpoint);

	return 0;
}

int techpoint_stop_video_stream(struct techpoint *techpoint)
{
	techpoint->std_locked = false;
	detect_thread_stop(techpoint);
	return 0;
}
