#include <linux/clk.h>
#include <linux/device.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/sysfs.h>
#include <linux/slab.h>
#include <linux/version.h>
#include <linux/rk-camera-module.h>
#include <media/media-entity.h>
#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-subdev.h>
#include <linux/pinctrl/consumer.h>
#include <linux/rk-preisp.h>
#include <asm/io.h>
#include <asm/uaccess.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/device.h>
#include <linux/miscdevice.h>
#include <linux/kstrtox.h>
#include <linux/string.h>

#define GS2971_VTS_MAX 0x7fff

#define DRIVER_VERSION		KERNEL_VERSION(0, 0x0, 0x01)
#define PIX_FORMAT			MEDIA_BUS_FMT_UYVY8_2X8
#define GS2971_NAME			"GS2971"
#define GS2971_DEVICE_NAME	"gs2971_bypass"

#define BUF_SIZE 32
#define GS2971_MAX_INST 8

#define CMD_GET_RESOLUTION  _IOR('G', 0, unsigned char)
/*gs2971获取分辨率寄存器地址：0x006, 最高位1为读，0为写*/
#define GS2971_GET_RESOLUTION_ADDR 0x8006

/*常见视频格式ID号定义，另外添加可以参考VESADMT或者CEA861标准*/
#define TV1080I50 0x0C
#define TV1080I60 0x0A
#define TV1080P25 0x0D
#define TV1080P30 0x0B
#define TV1080P50 0x2D
#define TV1080P60 0x2B
#define TV720P50  0x04
#define TV720P60  0x00

static struct class *gs2971_class;

struct regval {
	u16 addr;
	u8 val;
};

struct gs2971_mode {
	u32 width;
	u32 height;
	struct v4l2_fract max_fps;
	u32 hts_def;
	u32 vts_def;
	u32 exp_def;
	const struct regval *reg_list;
};

struct gs2971 {
    struct device   *dev;
	struct spi_device *spi;
	struct clk		*xvclk;
	struct gpio_desc	*reset_gpio;
	struct gpio_desc	*pwdn_gpio;

	struct v4l2_dv_timings timings;
	struct v4l2_subdev	subdev;
	struct media_pad	pad;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl	*vblank;
	struct mutex		mutex;
	bool			streaming;
	bool			power_on;
	const struct gs2971_mode *cur_mode;
	u32			module_index;
	const char		*module_facing;
	const char		*module_name;
	const char		*len_name;

    dev_t gs2971_devno;
    struct cdev gs2971_cdev;
    char name[BUF_SIZE];

    struct device *classdev;
    u16 dbg_val;
};

/*
 * One GS2971A per SDI input means several instances on one or two SPI buses.
 * Keep a small registry so every chip can be looked up by (bus, chip select)
 * instead of relying on a single global pointer.
 */
struct gs2971_inst {
	struct gs2971 *gs;
	unsigned int bus_num;
	unsigned int chip_select;
};

static struct gs2971_inst gs2971_insts[GS2971_MAX_INST];
static struct gs2971 *gs2971_last;	/* legacy single-instance users */
static DEFINE_MUTEX(gs2971_insts_lock);

static void gs2971_register_instance(struct gs2971 *gs)
{
	unsigned int i;

	mutex_lock(&gs2971_insts_lock);
	for (i = 0; i < GS2971_MAX_INST; i++) {
		if (gs2971_insts[i].gs)
			continue;
		gs2971_insts[i].gs = gs;
		gs2971_insts[i].bus_num = gs->spi->master->bus_num;
		gs2971_insts[i].chip_select = gs->spi->chip_select;
		break;
	}
	gs2971_last = gs;
	mutex_unlock(&gs2971_insts_lock);

	if (i == GS2971_MAX_INST)
		dev_warn(gs->dev, "too many GS2971 instances, lookup disabled\n");
}

static void gs2971_unregister_instance(struct gs2971 *gs)
{
	unsigned int i;

	mutex_lock(&gs2971_insts_lock);
	for (i = 0; i < GS2971_MAX_INST; i++) {
		if (gs2971_insts[i].gs != gs)
			continue;
		gs2971_insts[i].gs = NULL;
		gs2971_insts[i].bus_num = 0;
		gs2971_insts[i].chip_select = 0;
		break;
	}
	if (gs2971_last == gs) {
		gs2971_last = NULL;
		for (i = 0; i < GS2971_MAX_INST; i++) {
			if (gs2971_insts[i].gs) {
				gs2971_last = gs2971_insts[i].gs;
				break;
			}
		}
	}
	mutex_unlock(&gs2971_insts_lock);
}

#define to_gs2971(sd) container_of(sd, struct gs2971, subdev)

static const struct gs2971_mode supported_modes[] = {
    {
        .width = 720,
        .height = 480,
        .max_fps = {
            .numerator = 10000,
            .denominator = 600000,
        },
        .hts_def = 858,
        .vts_def = 525,
    },
    {
        .width = 1280,
        .height = 720,
        .max_fps = {
            .numerator = 10000,
            .denominator = 600000,
        },
        .hts_def = 1650,
        .vts_def = 750,
    },
    {
        .width = 1280,
        .height = 720,
        .max_fps = {
            .numerator = 10000,
            .denominator = 500000,
        },
        .hts_def = 1650,
        .vts_def = 750,
    },
    {
		.width = 1920,
		.height = 1080,
		.max_fps = {
			.numerator = 10000,
			.denominator = 600000,
		},
		.exp_def = 0x0100,
		.hts_def = 0x044c * 2,
		.vts_def = 0x0465,
	},
    {
		.width = 1920,
		.height = 1080,
		.max_fps = {
			.numerator = 10000,
			.denominator = 500000,
		},
		.exp_def = 0x0100,
		.hts_def = 0x044c * 2,
		.vts_def = 0x0465,
	},
    {
		.width = 1920,
		.height = 1080,
		.max_fps = {
			.numerator = 10000,
			.denominator = 300000,
		},
		.exp_def = 0x0100,
		.hts_def = 0x044c * 2,
		.vts_def = 0x0465,
	},
    {
		.width = 1920,
		.height = 1080,
		.max_fps = {
			.numerator = 10000,
			.denominator = 250000,
		},
		.exp_def = 0x0100,
		.hts_def = 0x044c * 2,
		.vts_def = 0x0465,
	},
    {
		.width = 1920,
		.height = 540,
		.max_fps = {
			.numerator = 10000,
			.denominator = 600000,
		},
		.hts_def = 2200,
		.vts_def = 562,
    }
};

static unsigned char gs2971_get_resolution(struct gs2971* gs2971)
{
    int ret = -1;
    unsigned short addr = GS2971_GET_RESOLUTION_ADDR;
    u8 code[2];
    u8 val[2];
    struct spi_device* spi;
    
    spi = gs2971->spi;
    code[0] = addr >> 8;
    code[1] = addr;

    ret = spi_write_then_read(spi, code, 2, &val, 2);
    if(ret < 0)
    {
        printk("write and read val failed\n");
        return -EIO;
    }

    return val[0];
}

/*
 * Raw read of the GS2971A video-format response (command word 0x8006).
 * Returns both bytes so callers can see every status bit the chip sends.
 * Exported for the RK628 BT1120->CSI driver, which must know whether an
 * input is present before it starts streaming.
 */
static int __gs2971_read_video_format(struct gs2971 *gs2971, u16 *raw)
{
	u8 code[2] = { GS2971_GET_RESOLUTION_ADDR >> 8,
		       GS2971_GET_RESOLUTION_ADDR & 0xff };
	u8 val[2] = { 0, 0 };
	int ret;

	if (!raw)
		return -EINVAL;

	mutex_lock(&gs2971->mutex);
	ret = spi_write_then_read(gs2971->spi, code, sizeof(code), val, sizeof(val));
	mutex_unlock(&gs2971->mutex);
	if (ret < 0) {
		dev_err(gs2971->dev, "gs2971 read video format failed: %d\n", ret);
		return -EIO;
	}

	*raw = ((u16)val[1] << 8) | val[0];

	return 0;
}

/*
 * Read the format of the GS2971A sitting on a specific SPI bus / chip select.
 * Each SDI channel has its own chip, so this is the API multi-channel users
 * (RK628 BT1120->CSI) should call.
 */
int gs2971_read_video_format_by_bus(unsigned int bus_num, unsigned int chip_select,
				    u16 *raw)
{
	struct gs2971 *gs2971 = NULL;
	unsigned int i;
	int ret;

	mutex_lock(&gs2971_insts_lock);
	for (i = 0; i < GS2971_MAX_INST; i++) {
		if (gs2971_insts[i].gs &&
		    gs2971_insts[i].bus_num == bus_num &&
		    gs2971_insts[i].chip_select == chip_select) {
			gs2971 = gs2971_insts[i].gs;
			break;
		}
	}
	if (!gs2971) {
		mutex_unlock(&gs2971_insts_lock);
		return -ENODEV;
	}
	ret = __gs2971_read_video_format(gs2971, raw);
	mutex_unlock(&gs2971_insts_lock);

	return ret;
}
EXPORT_SYMBOL_GPL(gs2971_read_video_format_by_bus);

/*
 * Legacy single-instance entry, shared by every SDI channel on multi-channel
 * boards. Returning the last probed chip alone is wrong: an idle chip reports
 * 0x1d ("unknown HD") and hides a live one. So scan the registered instances
 * and prefer the first one that reports a recognised standard, falling back to
 * the last probed chip when nothing is locked.
 */
static bool gs2971_code_is_known(u16 raw)
{
	switch (raw & 0xff) {
	case 0x2b:	/* 1080p60 */
	case 0x2d:	/* 1080p50 */
	case 0x0b:	/* 1080p30 */
	case 0x0d:	/* 1080p25 */
	case 0x0a:	/* 1080i60 */
	case 0x0c:	/* 1080i50 */
	case 0x04:	/* 720p50 */
	case 0x00:	/* 720p60 */
	case 0x3c:	/* 3G-SDI, 1080p60 raster */
		return true;
	default:
		return false;
	}
}

int gs2971_read_video_format(u16 *raw)
{
	struct gs2971 *pick = NULL;
	u16 val = 0;
	unsigned int i;
	int ret;

	if (!raw)
		return -EINVAL;

	mutex_lock(&gs2971_insts_lock);

	if (!gs2971_last) {
		mutex_unlock(&gs2971_insts_lock);
		return -EPROBE_DEFER;
	}

	for (i = 0; i < GS2971_MAX_INST; i++) {
		if (!gs2971_insts[i].gs)
			continue;
		if (__gs2971_read_video_format(gs2971_insts[i].gs, &val))
			continue;
		if (gs2971_code_is_known(val)) {
			pick = gs2971_insts[i].gs;
			break;
		}
	}

	if (pick) {
		*raw = val;
		ret = 0;
	} else {
		ret = __gs2971_read_video_format(gs2971_last, raw);
	}

	mutex_unlock(&gs2971_insts_lock);

	return ret;
}
EXPORT_SYMBOL_GPL(gs2971_read_video_format);

/*
 * Generic 16-bit register read, used by the debug sysfs attribute and by the
 * probe-time dump. Address bit15 selects read, the chip answers with 16 bits,
 * low byte first.
 */
static int gs2971_read_reg16(struct gs2971 *gs2971, u16 addr, u16 *val)
{
	u8 code[2] = { (addr >> 8) & 0xff, addr & 0xff };
	u8 data[2] = { 0, 0 };
	int ret;

	mutex_lock(&gs2971->mutex);
	ret = spi_write_then_read(gs2971->spi, code, sizeof(code), data, sizeof(data));
	mutex_unlock(&gs2971->mutex);
	if (ret < 0)
		return ret;

	*val = ((u16)data[0] << 8) | data[1];

	return 0;
}

static ssize_t gs2971_reg_show(struct device *dev, struct device_attribute *attr,
			       char *buf)
{
	struct gs2971 *gs2971 = dev_get_drvdata(dev);

	if (!gs2971)
		return -ENODEV;

	return sprintf(buf, "0x%04x\n", gs2971->dbg_val);
}

/*
 * echo 0x8006 > reg   -> read that register, result shows up here and in dmesg
 */
static ssize_t gs2971_reg_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct gs2971 *gs2971 = dev_get_drvdata(dev);
	u16 addr;
	u16 val = 0xdead;
	int ret;

	if (!gs2971)
		return -ENODEV;
	if (kstrtou16(buf, 0, &addr))
		return -EINVAL;

	ret = gs2971_read_reg16(gs2971, addr, &val);
	if (ret < 0) {
		dev_err(gs2971->dev, "reg 0x%04x read failed: %d\n", addr, ret);
		return ret;
	}
	gs2971->dbg_val = val;
	dev_info(gs2971->dev, "reg 0x%04x = 0x%04x\n", addr, val);

	return count;
}
static DEVICE_ATTR(reg, 0644, gs2971_reg_show, gs2971_reg_store);

/*
 * GSPI write: echo "0x06c 0x0020" > regw
 * Command word = 16-bit address with bit15=0 (write), followed by 16-bit data
 * MSB first. Needed for registers the chip only exposes by writing, e.g.
 * 0x06C DEL_LINE_CLK_SEL (PCLK quadrature phase) / DEL_LINE_OFFSET.
 * The value lands in dbg_val, so "cat reg" shows what was written.
 */
static ssize_t gs2971_regw_store(struct device *dev, struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct gs2971 *gs2971 = dev_get_drvdata(dev);
	char abuf[16] = {0};
	char vbuf[16] = {0};
	u16 addr = 0;
	u16 val = 0;
	u8 data[4];
	int ret;

	if (!gs2971)
		return -ENODEV;
	if (sscanf(buf, "%15s %15s", abuf, vbuf) != 2)
		return -EINVAL;
	if (kstrtou16(abuf, 0, &addr) || kstrtou16(vbuf, 0, &val))
		return -EINVAL;

	data[0] = (addr >> 8) & 0x7f;	/* bit15 = 0 -> write */
	data[1] = addr & 0xff;
	data[2] = (val >> 8) & 0xff;
	data[3] = val & 0xff;

	mutex_lock(&gs2971->mutex);
	ret = spi_write(gs2971->spi, data, sizeof(data));
	mutex_unlock(&gs2971->mutex);
	if (ret < 0) {
		dev_err(gs2971->dev, "reg 0x%04x write failed: %d\n", addr, ret);
		return ret;
	}

	gs2971->dbg_val = val;
	dev_info(gs2971->dev, "write reg 0x%04x = 0x%04x\n", addr, val);

	return count;
}
static DEVICE_ATTR(regw, 0644, gs2971_reg_show, gs2971_regw_store);

static void gs2971_probe_dump(struct gs2971 *gs2971)
{
	static const u16 addrs[] = { 0x8000, 0x8001, 0x8002, 0x8006 };
	u16 val;
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(addrs); i++) {
		ret = gs2971_read_reg16(gs2971, addrs[i], &val);
		if (ret < 0)
			dev_info(gs2971->dev, "probe reg 0x%04x read err %d\n",
				 addrs[i], ret);
		else
			dev_info(gs2971->dev, "probe reg 0x%04x = 0x%04x\n",
				 addrs[i], val);
	}
}

static int __gs2971_start_stream(struct gs2971 *gs2971)
{
	return 0;
}

static int __gs2971_stop_stream(struct gs2971 *gs2971)
{
	return 0;
}

static int gs2971_s_stream(struct v4l2_subdev *sd, int on)
{
	struct gs2971 *gs2971 = to_gs2971(sd);
	int ret = 0;

	mutex_lock(&gs2971->mutex);
	on = !!on;
	if (on == gs2971->streaming)
		goto unlock_and_return;

	if (on) {
		ret = pm_runtime_get_sync(&gs2971->spi->dev);
		if (ret < 0) {
			pm_runtime_put_noidle(&gs2971->spi->dev);
			goto unlock_and_return;
		}

		ret = __gs2971_start_stream(gs2971);
		if (ret) {
			v4l2_err(sd, "start stream failed while write regs\n");
			pm_runtime_put(&gs2971->spi->dev);
			goto unlock_and_return;
		}
	} else {
		__gs2971_stop_stream(gs2971);
		pm_runtime_put(&gs2971->spi->dev);
	}

	gs2971->streaming = on;
unlock_and_return:
	mutex_unlock(&gs2971->mutex);

	return ret;
}

#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
static int gs2971_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	struct gs2971 *gs2971 = to_gs2971(sd);
	struct v4l2_mbus_framefmt *try_fmt =
				v4l2_subdev_get_try_format(sd, fh->state, 0);
	const struct gs2971_mode *def_mode = &supported_modes[0];

	mutex_lock(&gs2971->mutex);
	/* Initialize try_fmt */
	try_fmt->width = def_mode->width;
	try_fmt->height = def_mode->height;
	try_fmt->code = PIX_FORMAT;
	try_fmt->field = V4L2_FIELD_NONE;
	mutex_unlock(&gs2971->mutex);
	/* No crop or compose */

	return 0;
}
#endif

static int gs2971_g_mbus_config(struct v4l2_subdev *sd, unsigned int pad,
				struct v4l2_mbus_config *config)
{
    /*外同步设置为V4L2_MBUS_PARALLEL*/
	config->type = V4L2_MBUS_PARALLEL;
	//config->type = V4L2_MBUS_BT656;
	config->bus.parallel.flags = V4L2_MBUS_HSYNC_ACTIVE_HIGH |
			V4L2_MBUS_VSYNC_ACTIVE_HIGH |
			V4L2_MBUS_PCLK_SAMPLE_RISING;
	return 0;
}

static int gs2971_g_frame_interval(struct v4l2_subdev *sd,
				   struct v4l2_subdev_frame_interval *fi)
{
	struct gs2971 *gs2971 = to_gs2971(sd);
	//const struct gs2971_mode *mode = gs2971->cur_mode;
    unsigned char val = 0;

	mutex_lock(&gs2971->mutex);
    /*修改获取帧率函数，否则media-ctl无法获取到正确帧率*/
    val = gs2971_get_resolution(gs2971);
	//fi->interval = mode->max_fps;
    switch(val)
    {
        case TV720P60:
            fi->interval = supported_modes[1].max_fps;
            break;
        case TV720P50:
            fi->interval = supported_modes[2].max_fps;
            break;
        case TV1080P60:
        case TV1080I60:
            fi->interval = supported_modes[3].max_fps;
            break;
        case TV1080P50:
        case TV1080I50:
            fi->interval = supported_modes[4].max_fps;
            break;
        case TV1080P30:
            fi->interval = supported_modes[5].max_fps;
            break;
        case TV1080P25:
            fi->interval = supported_modes[6].max_fps;
            break;
        default:
            fi->interval = supported_modes[5].max_fps;
            break;
    }
	mutex_unlock(&gs2971->mutex);

	return 0;
}

static int gs2971_querystd(struct v4l2_subdev *sd, v4l2_std_id *std)
{
	*std = V4L2_STD_ATSC;
	return 0;
}

static int gs2971_enum_frame_interval(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				       struct v4l2_subdev_frame_interval_enum *fie)
{
	if (fie->index >= ARRAY_SIZE(supported_modes))
		return -EINVAL;

	if (fie->code != PIX_FORMAT)
		return -EINVAL;

	fie->width = supported_modes[fie->index].width;
	fie->height = supported_modes[fie->index].height;
	fie->interval = supported_modes[fie->index].max_fps;
	return 0;
}

static int gs2971_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index != 0)
		return -EINVAL;
	code->code = PIX_FORMAT;

	return 0;
}

static int gs2971_enum_frame_sizes(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				   struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(supported_modes))
		return -EINVAL;

	if (fse->code != PIX_FORMAT)
		return -EINVAL;

	fse->min_width  = supported_modes[fse->index].width;
	fse->max_width  = supported_modes[fse->index].width;
	fse->max_height = supported_modes[fse->index].height;
	fse->min_height = supported_modes[fse->index].height;

	return 0;
}

static int gs2971_set_fmt(struct v4l2_subdev *sd,
		struct v4l2_subdev_state *sd_state,
			  struct v4l2_subdev_format *fmt)
{
	struct gs2971 *gs2971 = to_gs2971(sd);
	const struct gs2971_mode *mode;
    u8 val = 0;

	mutex_lock(&gs2971->mutex);

	mode = gs2971->cur_mode;
	fmt->format.code = PIX_FORMAT;
	fmt->format.width = mode->width;
	fmt->format.height = mode->height;
	fmt->format.field = V4L2_FIELD_NONE;
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
		//*v4l2_subdev_get_try_format(sd, cfg, fmt->pad) = fmt->format;
#else
		mutex_unlock(&gs2971->mutex);
		return -ENOTTY;
#endif
	} else {
		gs2971->cur_mode = mode;
	}

    /*添加分辨率获取函数，否则无法正确获取分辨率信息*/
    val = gs2971_get_resolution(gs2971);
    if(TV1080P25 == val || TV1080P30 == val || TV1080P50 == val || TV1080P60 == val){
        fmt->format.width = 1920;
        fmt->format.height = 1080;
	    fmt->format.field = V4L2_FIELD_NONE;
    }else if(TV720P50 == val || TV720P60 == val){
        fmt->format.width = 1280;
        fmt->format.height = 720;
	    fmt->format.field = V4L2_FIELD_NONE;
    }
    /*隔行扫描实际为两帧组成一个画面，应用实际采集还是按照1080采*/
    else if(TV1080I50 == val || TV1080I60 == val){
        fmt->format.width = 1920;
        fmt->format.height = 1080;
	    fmt->format.field = V4L2_FIELD_INTERLACED;
    }else{
        fmt->format.width = 64;
        fmt->format.height = 64;
	    fmt->format.field = V4L2_FIELD_NONE;
    };

	mutex_unlock(&gs2971->mutex);

	return 0;
}

static int gs2971_get_fmt(struct v4l2_subdev *sd,
		struct v4l2_subdev_state *sd_state,
			  struct v4l2_subdev_format *fmt)
{
	struct gs2971 *gs2971 = to_gs2971(sd);
	const struct gs2971_mode *mode = gs2971->cur_mode;
    unsigned char val = 0;

	mutex_lock(&gs2971->mutex);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
		//fmt->format = *v4l2_subdev_get_try_format(sd, cfg, fmt->pad);
#else
		mutex_unlock(&gs2971->mutex);
		return -ENOTTY;
#endif
	} else {
		fmt->format.width = mode->width;
		fmt->format.height = mode->height;
		fmt->format.code = PIX_FORMAT;
		fmt->format.field = V4L2_FIELD_NONE;
        
        /*添加分辨率获取函数，否则无法正确获取分辨率信息*/
        val = gs2971_get_resolution(gs2971);
        if(TV1080P25 == val || TV1080P30 == val || TV1080P50 == val || TV1080P60 == val)
        {
            fmt->format.width = 1920;
            fmt->format.height = 1080;
		    fmt->format.field = V4L2_FIELD_NONE;
        }else if(TV720P50 == val || TV720P60 == val)
        {
            fmt->format.width = 1280;
            fmt->format.height = 720;
		    fmt->format.field = V4L2_FIELD_NONE;
        }
        /*隔行扫描实际为两帧组成一个画面，应用实际采集还是按照1080采*/
        else if(TV1080I50 == val || TV1080I60 == val){
            fmt->format.width = 1920;
            fmt->format.height = 1080;
		    fmt->format.field = V4L2_FIELD_INTERLACED;
        }else{
            fmt->format.width = 64;
            fmt->format.height = 64;
		    fmt->format.field = V4L2_FIELD_NONE;
        };
	}
	mutex_unlock(&gs2971->mutex);

	return 0;
}

static int gs2971_s_power(struct v4l2_subdev *sd, int on)
{
	struct gs2971 *gs2971 = to_gs2971(sd);
	int ret = 0;

	mutex_lock(&gs2971->mutex);

	/* If the power state is not modified - no work to do. */
	if (gs2971->power_on == !!on)
		goto unlock_and_return;

	if (on) {
		ret = pm_runtime_get_sync(&gs2971->spi->dev);
		if (ret < 0) {
			pm_runtime_put_noidle(&gs2971->spi->dev);
			goto unlock_and_return;
		}

		gs2971->power_on = true;
	} else {
		pm_runtime_put(&gs2971->spi->dev);
		gs2971->power_on = false;
	}

unlock_and_return:
	mutex_unlock(&gs2971->mutex);

	return ret;
}

static int __gs2971_power_on(struct gs2971 *gs2971)
{
	int ret;

	/*
	 * The GS2971A runs off an external 27MHz XTAL; until that clock is
	 * actually enabled its SPI slave port does not answer and reads come
	 * back as 0xff / 0x00. Four chips share the same clock, the clock
	 * framework keeps the enable count.
	 */
	ret = clk_prepare_enable(gs2971->xvclk);
	if (ret) {
		dev_err(gs2971->dev, "failed to enable xvclk: %d\n", ret);
		return ret;
	}
	usleep_range(2000, 3000);

	return 0;
}

static void __gs2971_power_off(struct gs2971 *gs2971)
{
	clk_disable_unprepare(gs2971->xvclk);
}

static int gs2971_runtime_resume(struct device *dev)
{
	//struct i2c_client *client = to_i2c_client(dev);
	//struct v4l2_subdev *sd = i2c_get_clientdata(client);
	//struct gs2971 *gs2971 = to_gs2971(sd);

	//return __gs2971_power_on(gs2971);
    return 0;
}

static int gs2971_runtime_suspend(struct device *dev)
{
	//struct i2c_client *client = to_i2c_client(dev);
	//struct v4l2_subdev *sd = i2c_get_clientdata(client);
	//struct gs2971 *gs2971 = to_gs2971(sd);

	//__gs2971_power_off(gs2971);

	return 0;
}

static const struct dev_pm_ops gs2971_pm_ops = {
	SET_RUNTIME_PM_OPS(gs2971_runtime_suspend,
			   gs2971_runtime_resume, NULL)
};

#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
static const struct v4l2_subdev_internal_ops gs2971_internal_ops = {
	.open = gs2971_open,
};
#endif

static const struct v4l2_subdev_core_ops gs2971_core_ops = {
	.s_power = gs2971_s_power,
};

static const struct v4l2_subdev_video_ops gs2971_video_ops = {
	.s_stream = gs2971_s_stream,
	//.g_mbus_config = gs2971_g_mbus_config,
	.g_frame_interval = gs2971_g_frame_interval,
	.querystd = gs2971_querystd,
};

static const struct v4l2_subdev_pad_ops gs2971_pad_ops = {
	.enum_mbus_code = gs2971_enum_mbus_code,
	.enum_frame_size = gs2971_enum_frame_sizes,
	.enum_frame_interval = gs2971_enum_frame_interval,
	.get_fmt = gs2971_get_fmt,
	.set_fmt = gs2971_set_fmt,
    .get_mbus_config = gs2971_g_mbus_config,
};

static const struct v4l2_subdev_ops gs2971_subdev_ops = {
	.core	= &gs2971_core_ops,
	.video	= &gs2971_video_ops,
	.pad	= &gs2971_pad_ops,
};

static int gs2971_set_ctrl(struct v4l2_ctrl *ctrl)
{
    switch(ctrl->id) {
        /*添加V4L2_CID_VBLANK防止内核段错误，里面不需要做处理*/
        case V4L2_CID_VBLANK:
            break;
        default:
            break;
    }

    return 0;
}

static const struct v4l2_ctrl_ops gs2971_ctrl_ops = {
    .s_ctrl = gs2971_set_ctrl,
};

static int gs2971_reset(struct gs2971* gs2971)
{
	if (!gs2971->reset_gpio || IS_ERR(gs2971->reset_gpio))
		return 0;

	/*
	 * reset-gpios is GPIO_ACTIVE_LOW: value 1 asserts reset (line driven
	 * low), value 0 releases it. The chip must be LEFT RELEASED, otherwise
	 * its SPI slave port never answers and every read returns 0xffff.
	 */
	gpiod_set_value_cansleep(gs2971->reset_gpio, 1);
	usleep_range(300*1000, 310*1000);
	gpiod_set_value_cansleep(gs2971->reset_gpio, 0);
	/*
	 * Do not touch the GSPI port immediately after releasing reset: the
	 * internal PLL / serial output needs time to come up, and talking too
	 * early returns 0xffff (floating) or 0x0000. Give it one full second.
	 */
	msleep(1000);

	return 0;
}

static int gs2971_fops_open(struct inode* inode, struct file* file){
    int minor;
    struct gs2971 *gs2971;

    minor = MINOR(inode->i_rdev);
    gs2971 = container_of(inode->i_cdev, struct gs2971, gs2971_cdev);

    dev_info(gs2971->dev, "%s\n", __func__);
    return 0;
}

static int gs2971_close(struct inode* inode, struct file* file){
    int minor;
    struct gs2971 *gs2971;

    minor = MINOR(inode->i_rdev);
    gs2971 = container_of(inode->i_cdev, struct gs2971, gs2971_cdev);

    dev_info(gs2971->dev, "%s\n", __func__);
    return 0;
}

static long gs2971_ioctl(struct file* file, unsigned int cmd, unsigned long arg)
{
    void __user *argp = (void __user*)arg;
    
    int ret = -1;
    unsigned char val;
    struct inode *inode;
    int minor;
    struct gs2971 *gs2971;

    inode = file->f_path.dentry->d_inode;
    minor = MINOR(inode->i_rdev);
    gs2971 = container_of(inode->i_cdev, struct gs2971, gs2971_cdev);

    switch(cmd)
    {
        case CMD_GET_RESOLUTION:
            val = gs2971_get_resolution(gs2971);
            ret = copy_to_user(argp, (const void*)&val, sizeof(unsigned char));
            if(ret)
            {
                dev_err(gs2971->dev, "gs2971 copy_to_user failed\n");
                return -EIO;
            }
            break;
        default:
            break;
    }

    return 0;
}

static struct file_operations gs2971_fops = {
    .owner = THIS_MODULE,
    .open = gs2971_fops_open,
    .release = gs2971_close,
    .unlocked_ioctl = gs2971_ioctl,
};

/*
 * GSPI is a CPOL=0 / CPHA=0 bus only. Measured on this board: a live chip
 * returns 0x0100 from 0x001 in mode 0, while mode 1/2/3 return 0xffff /
 * 0x7fff / 0x8080 garbage. So the mode is pinned to 0 and, instead of
 * scanning modes, we wait after reset until the chip actually answers.
 *
 * The wait also covers the daisy-chain: the chip at the end of the chain is
 * held in reset by its own probe, which runs later, so the head chip can
 * legitimately return 0xffff for a few seconds after power-up.
 */
static int gs2971_wait_ready(struct gs2971 *gs2971, const char *tag)
{
	u16 v = 0;
	int i;

	for (i = 0; i < 20; i++) {
		if (!gs2971_read_reg16(gs2971, 0x8001, &v) && v == 0x0100) {
			dev_info(gs2971->dev, "%s: chip ready after %d ms (0x001=0x%04x)\n",
				 tag, i * 200, v);
			return 0;
		}
		msleep(200);
	}

	dev_warn(gs2971->dev, "%s: no answer after reset, last 0x001=0x%04x\n",
		 tag, v);
	return -ETIMEDOUT;
}

/*
 * SDI parallel bus: the 16-bit data eye on this board is only marginally
 * stable when PCLK is sampled on its nominal phase - the BT1120 receiver
 * then duplicates/shifts a couple of pixels per line (visible as doubled
 * glyph edges and occasional 1-row colour lines). Move PCLK to the
 * quadrature phase (0x06C bit5 DEL_LINE_CLK_SEL) so the sample point sits
 * in the middle of the data window. Verified on VMS3: nominal phase gives
 * ghosting, quadrature is clean.
 */
static int gs2971_set_pclk_quadrature(struct gs2971 *gs2971)
{
	u16 old = 0xdead;
	u16 val = 0x0020;	/* bit5 DEL_LINE_CLK_SEL, offset 0 */
	u8 data[4];
	int ret;

	/*
	 * Do NOT read-modify-write: 0x06C comes back as garbage (e.g. 0x01DF)
	 * on this bus right after reset, and OR-ing bit5 into that value
	 * produced 0x01FF (offset 31 + bit8), which kills the BT1120 link.
	 * A blind write of the known-good value is what actually works.
	 */
	if (gs2971_read_reg16(gs2971, 0x006c, &old))
		old = 0xdead;

	data[0] = 0x00;			/* address 0x006C, bit15=0 -> write */
	data[1] = 0x6c;
	data[2] = (val >> 8) & 0xff;
	data[3] = val & 0xff;

	mutex_lock(&gs2971->mutex);
	ret = spi_write(gs2971->spi, data, sizeof(data));
	mutex_unlock(&gs2971->mutex);

	dev_info(gs2971->dev, "PCLK quadrature: 0x06c %04x -> %04x (%s)\n",
		 old, val, ret ? "failed" : "ok");

	return ret;
}

static int gs2971_probe(struct spi_device* spi)
{
	struct device *dev = &spi->dev;
	struct gs2971 *gs2971;
	struct v4l2_subdev *sd;
	char facing[2];
	s64 vblank_def;
    struct v4l2_ctrl_handler *handler;
	int ret;

	dev_info(dev, "gs2971a driver version: %02x.%02x.%02x",
		DRIVER_VERSION >> 16,
		(DRIVER_VERSION & 0xff00) >> 8,
		DRIVER_VERSION & 0x00ff);

	gs2971 = devm_kzalloc(dev, sizeof(*gs2971), GFP_KERNEL);
	if (!gs2971)
		return -ENOMEM;

	gs2971->spi = spi;
    gs2971->dev = &spi->dev;
	spi_set_drvdata(spi, gs2971);
	gs2971->cur_mode = &supported_modes[5];
    handler = &gs2971->ctrl_handler;

	gs2971->xvclk = devm_clk_get(dev, "xvclk");
	if (IS_ERR(gs2971->xvclk)) {
		dev_err(dev, "Failed to get xvclk\n");
		return -EINVAL;
	}

	gs2971->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(gs2971->reset_gpio))
		dev_warn(dev, "Failed to get reset-gpios\n");

	gs2971->pwdn_gpio = devm_gpiod_get(dev, "pwdn", GPIOD_OUT_LOW);
	if (IS_ERR(gs2971->pwdn_gpio))
		dev_warn(dev, "Failed to get pwdn-gpios\n");

	mutex_init(&gs2971->mutex);

	sd = &gs2971->subdev;
	v4l2_spi_subdev_init(sd, spi, &gs2971_subdev_ops);

    ret = v4l2_ctrl_handler_init(handler, 8);
    if(ret)
        return ret;
    handler->lock = &gs2971->mutex;

	vblank_def = gs2971->cur_mode->vts_def - gs2971->cur_mode->height;
	gs2971->vblank = v4l2_ctrl_new_std(handler, &gs2971_ctrl_ops,
				V4L2_CID_VBLANK, vblank_def,
				GS2971_VTS_MAX - gs2971->cur_mode->height,
				1, vblank_def);
    if(handler->error){
        ret = handler->error;
        dev_err(dev, "gs2971 failed to init controls(%d)\n", ret);
        goto err_free_handler;
    }
    gs2971->subdev.ctrl_handler = handler;

	ret = __gs2971_power_on(gs2971);
	if (ret)
		goto err_free_handler;

#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
	sd->internal_ops = &gs2971_internal_ops;
	sd->flags |= V4L2_SUBDEV_FL_HAS_DEVNODE |
		     V4L2_SUBDEV_FL_HAS_EVENTS;
#endif

#if defined(CONFIG_MEDIA_CONTROLLER)
	gs2971->pad.flags = MEDIA_PAD_FL_SOURCE;
	sd->entity.function = MEDIA_ENT_F_CAM_SENSOR;
	ret = media_entity_pads_init(&sd->entity, 1, &gs2971->pad);
	if (ret < 0)
		goto err_power_off;
#endif

	memset(facing, 0, sizeof(facing));

	if (!sd->dev)
		dev_err(dev, "sd dev is null\n");

	snprintf(sd->name, sizeof(sd->name), "m%02d_%s_%s %s",
		 gs2971->module_index, facing,
		 GS2971_NAME, dev_name(sd->dev));

	ret = v4l2_async_register_subdev_sensor(sd);
	if (ret) {
		dev_err(dev, "v4l2 async register subdev failed\n");
		goto err_clean_entity;
	}

	ret = spi_setup(spi);
	if (ret < 0) {
		dev_err(dev, "ERR: fail to setup spi\n");
		return -1;
	}

	dev_info(dev, "%s:name=%s,bus_num=%d,cs=%d,mode=%d,speed=%d\n", __func__, spi->modalias, spi->master->bus_num, spi->chip_select, spi->mode, spi->max_speed_hz);

    /*字符设备创建*/
    ret = alloc_chrdev_region(&gs2971->gs2971_devno, 0, 1, GS2971_DEVICE_NAME);
    if(ret){
        dev_err(dev, "alloc_chrdev_region failed\n");
        goto err_clean_entity;
    }
    cdev_init(&gs2971->gs2971_cdev, &gs2971_fops);
    gs2971->gs2971_cdev.owner = THIS_MODULE;
    ret = cdev_add(&gs2971->gs2971_cdev, gs2971->gs2971_devno, 1);
    if(ret){
        dev_err(dev, "cdev_add failed ret:%d\n ", ret);
        goto err_cdev_add;
    }
    /*
     * One chip per SDI input: the sysfs class device and /dev node must be
     * unique per instance, otherwise the second probe dies with
     * "cannot create duplicate filename '/class/gs2971_bypass/gs2971_bypass'".
     * bus 0 / cs 0 keeps the historical name for existing userspace tools.
     */
    if (spi->master->bus_num == 0 && spi->chip_select == 0)
        snprintf(gs2971->name, sizeof(gs2971->name), "%s", GS2971_DEVICE_NAME);
    else
        snprintf(gs2971->name, sizeof(gs2971->name), "%s_%d_%d",
                 GS2971_DEVICE_NAME, spi->master->bus_num, spi->chip_select);

    gs2971->classdev = device_create(gs2971_class,
            dev, gs2971->gs2971_devno,
            gs2971,
            "%s", gs2971->name);
    if (IS_ERR(gs2971->classdev)) {
        dev_err(dev, "failed to device_create %s: %ld\n",
                gs2971->name, PTR_ERR(gs2971->classdev));
        gs2971->classdev = NULL;
        goto err_dev_create;
    }
    if (device_create_file(gs2971->classdev, &dev_attr_reg)) {
        dev_warn(dev, "failed to create reg debug attribute\n");
    }
    if (device_create_file(gs2971->classdev, &dev_attr_regw)) {
        dev_warn(dev, "failed to create regw debug attribute\n");
    }

	/*
	 * GSPI is CPOL=0 / CPHA=0 only, pin it here before any transfer so a
	 * wrong devicetree/board default cannot leak into the first read.
	 */
	spi->mode &= ~(SPI_CPOL | SPI_CPHA);
	spi->bits_per_word = 8;
	ret = spi_setup(spi);
	if (ret < 0)
		dev_err(dev, "spi_setup(mode 0) failed %d\n", ret);

	//芯片复位
    dev_info(dev, "gs2971 reset (%s, bus %d cs %d)\n", gs2971->name,
             spi->master->bus_num, spi->chip_select);
	gs2971_reset(gs2971);
	/* 复位释放后静置 1s，再重试到芯片应答才继续 */
	gs2971_wait_ready(gs2971, "probe");
	gs2971_probe_dump(gs2971);

	{
		int q = gs2971_set_pclk_quadrature(gs2971);

		if (q)
			dev_warn(dev, "set PCLK quadrature failed: %d\n", q);
	}

	gs2971_register_instance(gs2971);

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_idle(dev);

	return 0;

err_dev_create:
    cdev_del(&gs2971->gs2971_cdev);

err_cdev_add:
    unregister_chrdev_region(gs2971->gs2971_devno, 1);
err_clean_entity:
#if defined(CONFIG_MEDIA_CONTROLLER)
	media_entity_cleanup(&sd->entity);
#endif
err_power_off:
	__gs2971_power_off(gs2971);
err_free_handler:
	v4l2_ctrl_handler_free(&gs2971->ctrl_handler);

	mutex_destroy(&gs2971->mutex);

	return ret;
}

static void gs2971_remove(struct spi_device* spi)
{
	struct gs2971 *gs2971 = spi_get_drvdata(spi);
	struct v4l2_subdev *sd = &gs2971->subdev;

	gs2971_unregister_instance(gs2971);

	v4l2_async_unregister_subdev(sd);
#if defined(CONFIG_MEDIA_CONTROLLER)
	media_entity_cleanup(&sd->entity);
#endif
	v4l2_ctrl_handler_free(&gs2971->ctrl_handler);

	if (gs2971->classdev) {
		device_remove_file(gs2971->classdev, &dev_attr_reg);
		device_remove_file(gs2971->classdev, &dev_attr_regw);
		device_destroy(gs2971_class, gs2971->gs2971_devno);
		gs2971->classdev = NULL;
	}
	cdev_del(&gs2971->gs2971_cdev);
	unregister_chrdev_region(gs2971->gs2971_devno, 1);

	pm_runtime_disable(&spi->dev);
	if (!pm_runtime_status_suspended(&spi->dev))
		__gs2971_power_off(gs2971);
	pm_runtime_set_suspended(&spi->dev);

	mutex_destroy(&gs2971->mutex);
}

#if IS_ENABLED(CONFIG_OF)
static const struct of_device_id gs2971_of_match[] = {
	{ .compatible = "semtech,gs2971" },
	{},
};
MODULE_DEVICE_TABLE(of, gs2971_of_match);
#endif

/*
 * Needed as well as the OF table: without it the SPI core warns
 * "SPI driver GS2971 has no spi_device_id for semtech,gs2971" on every probe.
 */
static const struct spi_device_id gs2971_spi_ids[] = {
	{ "gs2971", 0 },
	{ "semtech,gs2971", 0 },
	{},
};
MODULE_DEVICE_TABLE(spi, gs2971_spi_ids);

static struct spi_driver gs2971_spi_driver = {
	.driver = {
		.name = GS2971_NAME,
		.of_match_table = of_match_ptr(gs2971_of_match),
        .owner = THIS_MODULE,
	},
	.id_table	= gs2971_spi_ids,
	.probe		= &gs2971_probe,
	.remove		= &gs2971_remove,
};

static int __init gs2971_mod_init(void)
{
	int ret;

	/* Created once for the whole driver, removed in gs2971_mod_exit(). */
	gs2971_class = class_create(THIS_MODULE, GS2971_DEVICE_NAME);
	if (IS_ERR(gs2971_class)) {
		pr_err("gs2971: class_create failed: %ld\n", PTR_ERR(gs2971_class));
		ret = PTR_ERR(gs2971_class);
		gs2971_class = NULL;
		return ret;
	}

	ret = spi_register_driver(&gs2971_spi_driver);
	if (ret) {
		pr_err("gs2971: spi_register_driver failed: %d\n", ret);
		class_destroy(gs2971_class);
		gs2971_class = NULL;
	}

	return ret;
}

static void __exit gs2971_mod_exit(void)
{
	spi_unregister_driver(&gs2971_spi_driver);
	if (gs2971_class) {
		class_destroy(gs2971_class);
		gs2971_class = NULL;
	}
}

device_initcall_sync(gs2971_mod_init);
module_exit(gs2971_mod_exit);

MODULE_DESCRIPTION("gs2971 driver");
MODULE_LICENSE("GPL v2");


