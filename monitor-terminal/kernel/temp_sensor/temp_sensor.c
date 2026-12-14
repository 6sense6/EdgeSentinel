// SPDX-License-Identifier: GPL-2.0
/*
 * temp_sensor.c - EdgeSentinel 温度传感器驱动
 *
 * 内核版本: Linux 6.8（本机虚拟机已核实）
 * 对应正点原子章节: 第 40/42/50/51/52/61 章
 *
 * Day 1 范围: insmod -> i2c 匹配 -> probe -> /dev/temp_sensor -> read(1字节)
 * Day 2 范围: timer+work 两段式采样、等待队列、阻塞/非阻塞读、poll、sysfs。
 *   新增代码按节填入，不打破分节结构。
 *
 * 设备实例化: echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device
 *   驱动以 i2c_device_id 名 "temp_sensor" 匹配; 真实板子走 DT compatible（代码同时保留）。
 *
 * ============================================================
 * 内部架构（文件内分节，不是多文件）:
 *   第 1 节: 头文件与模块元信息
 *   第 2 节: 常量与数据结构
 *   第 3 节: 传感器 I/O 层（Day1=read直读; Day2=work读+缓存）
 *   第 4 节: 字符设备文件操作 (fops)
 *   第 5 节: 字符设备注册/注销工具函数
 *   第 6 节: i2c 驱动框架 (probe/remove/match)
 *   第 7 节: 模块生命周期 (init/exit)
 *   第 8 节: 许可证与作者
 *
 * 分节目的: L2 提取 sensor_core 时，第3/4/5 节搬过去改改就能用，
 *   不需要从泥团里挖。不会在 Day 1 拆多文件（过度设计）。
 * ============================================================
 */

/* ────────── 第 1 节: 头文件与模块元信息 ────────── */

#define pr_fmt(fmt) "temp_sensor: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/i2c.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/timer.h>
#include <linux/workqueue.h>
#include <linux/ktime.h>

#include "temp_reading.h"


/* ────────── 第 2 节: 常量与数据结构 ────────── */

#define TEMP_SENSOR_DRV_NAME  "temp_sensor"
#define TEMP_SENSOR_CLASS     "sensors"               /* sysfs: /sys/class/sensors/ */
#define TEMP_SENSOR_REG_TEMP  0x00               /* 温度寄存器，单位 0.1°C */
#define TEMP_SENSOR_REG_ID    0x01               /* 状态/ID 寄存器（只读） */

/* 采样间隔: 默认 500ms，sysfs interval_ms 可改。范围 [100, 60000]ms。 */
#define TEMP_SENSOR_DEFAULT_INTERVAL_MS  500u
#define TEMP_SENSOR_MIN_INTERVAL_MS      100u
#define TEMP_SENSOR_MAX_INTERVAL_MS      60000u

/*
 * 驱动私有数据 —— 每个匹配到的 i2c 设备一份。
 * 通过 i2c_set_clientdata / dev_get_drvdata / container_of(cdev) 获取。
 *
 * Day 2 追加字段:
 *   lock        保护采样缓存(milli_c/ts_us) + interval_ms；
 *               进程上下文持有（work / read / sysfs store），可睡眠锁。
 *   wq          阻塞读的等待队列；wait_event/wake_up 自身线程安全，无需额外锁。
 *   timer       定时触发采样（软中断上下文，只 schedule_work + 重调度）。
 *   work        真正的采样动作（进程上下文，I2C 传输 + 更新缓存）。
 *   milli_c     最新温度（毫摄氏度），-1 表示尚无有效采样。
 *   ts_us       采样时刻（微秒，CLOCK_MONOTONIC）。
 *   interval_ms 采样周期，sysfs store 与 work 通过 lock 互斥。
 */
struct temp_sensor_data {
	struct i2c_client *client;
	struct cdev cdev;

	struct mutex lock;
	wait_queue_head_t wq;
	struct timer_list timer;
	struct work_struct work;
	s32 milli_c;
	s64 ts_us;
	u32 interval_ms;
};

/*
 * 模块级全局资源 —— 在 §7 init/exit 中创建/销毁。
 * 此处前向定义是因为 probe(§6) 注册 cdev 时需引用它们。
 * L2 迁移: 移到 sensor_core 的 init/exit 管理。
 */
static dev_t temp_sensor_devt;
static struct class *temp_sensor_class;


/* ────────── 第 3 节: 传感器 I/O 层 ────────── */

/*
 * temp_sensor_read_reg - 从 I2C 总线读温度寄存器原值。
 *
 * Day 1: 由 read() 直接调用（进程上下文，可睡眠，没问题）。
 * Day 2: 由 work 函数调用（进程上下文），read() 改为从缓存读。
 * L2:   对应 sensor_ops->read_raw 回调。
 *
 * 调用上下文: 进程上下文（work 函数）。
 * 返回: 寄存器字节值 (0~255)，失败返回负 errno。
 */
static inline int temp_sensor_read_reg(struct i2c_client *client)
{
	int ret;

	ret = i2c_smbus_read_byte_data(client, TEMP_SENSOR_REG_TEMP);
	if (ret < 0)
		dev_err(&client->dev, "I2C read reg 0x%02x failed: %d\n",
			TEMP_SENSOR_REG_TEMP, ret);
	return ret;
}

/*
 * temp_sensor_work_fn - 真正的采样动作（workqueue 进程上下文）。
 *
 * 为什么不能把这段放进 timer 回调: timer 运行在软中断上下文
 * （TIMER_SOFTIRQ），原子上下文禁止睡眠；而 i2c_smbus_read_byte_data
 * 底层会持 adapter mutex、可能因 clock stretching 而睡眠。
 * 两段式把"何时采"(timer)与"怎么采"(work)分开，缓存读写都在进程
 * 上下文，统一用 mutex 保护，无需 spinlock。ADR#2。
 *
 * 调用上下文: 进程上下文（workqueue）。
 */
static void temp_sensor_work_fn(struct work_struct *work)
{
	struct temp_sensor_data *data =
		container_of(work, struct temp_sensor_data, work);
	int ret;
	s32 milli_c;

	ret = temp_sensor_read_reg(data->client);
	if (ret < 0)
		return;		/* 读失败：保留旧缓存，不唤醒、不更新 */

	/* 寄存器单位 0.1°C -> 毫摄氏度: 0x2a=42 -> 4200m°C (4.2°C) */
	milli_c = (s32)ret * 100;

	mutex_lock(&data->lock);
	data->milli_c = milli_c;
	data->ts_us = ktime_to_us(ktime_get_boottime());
	mutex_unlock(&data->lock);

	wake_up(&data->wq);
}

/*
 * temp_sensor_timer_cb - 定时器回调，触发一次采样并重调度。
 *
 * 软中断上下文，禁止睡眠/禁止 mutex_lock，只做两件事:
 *   1) schedule_work 把真正的 I2C 读延后到 work 进程上下文
 *   2) mod_timer 安排下一次触发
 *
 * 调用上下文: 软中断上下文（TIMER_SOFTIRQ）。
 */
static void temp_sensor_timer_cb(struct timer_list *t)
{
	struct temp_sensor_data *data = from_timer(data, t, timer);

	schedule_work(&data->work);
	mod_timer(&data->timer, jiffies + msecs_to_jiffies(data->interval_ms));
}


/* ────────── 第 4 节: 字符设备文件操作 (fops) ────────── */

static int temp_sensor_open(struct inode *inode, struct file *filp)
{
	/*
	 * inode->i_cdev 指向 probe 里 cdev_init / cdev_add 注册的 cdev，
	 * container_of 反推回私有数据，存入 filp->private_data 供后续用。
	 */
	filp->private_data = container_of(inode->i_cdev,
					   struct temp_sensor_data, cdev);
	return 0;
}

/*
 * temp_sensor_read - 从缓存读最新一次采样，返回 struct temp_reading。
 *
 * Day 2: 不再直接读 I2C，改从缓存读（work 函数已采好）。
 *   - 阻塞:   缓存无有效数据时 wait_event_interruptible 睡，等 work 的 wake_up。
 *   - 非阻塞: O_NONBLOCK 且无数据 -> -EAGAIN。
 *   - 一次返回一个完整 struct temp_reading，长度固定 sizeof。
 *
 * 调用上下文: 进程上下文（read 系统调用，可睡眠）。
 * 返回: 实际拷贝字节数(固定 sizeof(struct temp_reading))，失败负 errno。
 */
static ssize_t temp_sensor_read(struct file *filp, char __user *buf,
			    size_t count, loff_t *ppos)
{
	struct temp_sensor_data *data = filp->private_data;
	struct temp_reading rd;
	int ret;

	if (count < sizeof(struct temp_reading))
		return -EINVAL;

	/*
	 * 非阻塞: O_NONBLOCK 且无数据 -> 立即返回 -EAGAIN，不睡眠。
	 * wait_event_* 宏不感知文件标志，必须在这里显式判断。
	 */
	if (filp->f_flags & O_NONBLOCK) {
		if (data->milli_c < 0)
			return -EAGAIN;
	} else {
		/*
		 * 阻塞等待: 有有效采样则立即返回; 否则睡到 work 唤醒或被信号打断。
		 * 条件在锁外判断，拿到数据后加锁拷贝，保证读到一致的一条。
		 */
		ret = wait_event_interruptible(data->wq, data->milli_c >= 0);
		if (ret)
			return ret;	/* 被信号打断，返回 -ERESTARTSYS */
	}

	mutex_lock(&data->lock);
	if (data->milli_c < 0) {
		/* 被唤醒但尚无数据（理论上不会发生，防御性检查） */
		mutex_unlock(&data->lock);
		return -EAGAIN;
	}
	rd.milli_c = data->milli_c;
	rd.ts_us = data->ts_us;
	mutex_unlock(&data->lock);

	/*
	 * copy_to_user 必须检查返回值:
	 *   返回非零 = 用户地址非法或缺页不可修复 →
	 *   不能当成功返回，否则用户态读到半截数据或内核数据泄露。
	 *   面试高频追问点（ADR#13）。
	 */
	if (copy_to_user(buf, &rd, sizeof(rd)))
		return -EFAULT;

	return sizeof(rd);
}

/*
 * temp_sensor_poll - 轮询就绪状态。
 *
 * poll_wait 把等待队列头注册进 poll 表，数据就绪时内核自动唤醒。
 * 有有效采样 -> 返回 POLLIN（可读）。
 */
static __poll_t temp_sensor_poll(struct file *filp, poll_table *wait)
{
	struct temp_sensor_data *data = filp->private_data;
	__poll_t mask = 0;

	poll_wait(filp, &data->wq, wait);

	if (data->milli_c >= 0)
		mask |= POLLIN | POLLRDNORM;

	return mask;
}

static int temp_sensor_release(struct inode *inode, struct file *filp)
{
	filp->private_data = NULL;
	return 0;
}

static const struct file_operations temp_sensor_fops = {
	.owner   = THIS_MODULE,
	.open    = temp_sensor_open,
	.read    = temp_sensor_read,
	.poll    = temp_sensor_poll,
	.release = temp_sensor_release,
};


/* ────────── 第 4.5 节: sysfs 属性 ────────── */

/*
 * temp_show - 返回最新温度（毫摄氏度）。
 *
 * 属性名不能用 "current"：它是内核保留宏（asm/current.h 里
 * #define current get_current()），DEVICE_ATTR_RO(current) 展开时会
 * 被宏替换成 get_current() 导致编译错误。故命名 temp。
 *
 * 单位与 struct temp_reading.milli_c、后续导出符号
 * temp_sensor_get_milli_c() 对齐，避免两套换算。
 * 无有效采样时返回 -EAGAIN（0 也可表示 0°C，不能用 0 表达"无数据"）。
 */
static ssize_t temp_show(struct device *dev,
			 struct device_attribute *attr, char *buf)
{
	struct temp_sensor_data *data = dev_get_drvdata(dev);
	s32 milli_c;

	mutex_lock(&data->lock);
	milli_c = data->milli_c;
	mutex_unlock(&data->lock);

	if (milli_c < 0)
		return -EAGAIN;

	return sysfs_emit(buf, "%d\n", milli_c);
}

static ssize_t interval_ms_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct temp_sensor_data *data = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", data->interval_ms);
}

/*
 * interval_ms_store - 设置采样周期并立即生效。
 *
 * 校验范围 [MIN, MAX]，通过后 mod_timer 重调度。
 * 与 work 函数通过 lock 互斥（都在进程上下文）。
 *
 * 调用上下文: 进程上下文（sysfs store）。
 */
static ssize_t interval_ms_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct temp_sensor_data *data = dev_get_drvdata(dev);
	u32 val;
	int ret;

	ret = kstrtou32(buf, 0, &val);
	if (ret)
		return ret;

	if (val < TEMP_SENSOR_MIN_INTERVAL_MS ||
	    val > TEMP_SENSOR_MAX_INTERVAL_MS)
		return -EINVAL;

	mutex_lock(&data->lock);
	data->interval_ms = val;
	mutex_unlock(&data->lock);

	/* 立即生效: 重排下一次采样时刻 */
	mod_timer(&data->timer, jiffies + msecs_to_jiffies(val));

	return count;
}

static DEVICE_ATTR_RO(temp);
static DEVICE_ATTR_RW(interval_ms);

static struct attribute *temp_sensor_attrs[] = {
	&dev_attr_temp.attr,
	&dev_attr_interval_ms.attr,
	NULL,
};
ATTRIBUTE_GROUPS(temp_sensor);	/* 生成 temp_sensor_groups[] */


/* ────────── 第 5 节: 字符设备注册/注销工具函数 ────────── */

/*
 * temp_sensor_cdev_register - 注册字符设备并创建 /dev/temp_sensor + sysfs 属性。
 *
 * cdev_add / device_create_with_groups 均无 devm 版本，失败需 goto 逆序清理。
 * 这里作为独立函数抽出来而非内联在 probe 里，是为了:
 *   1) probe 保持简洁（只描述"做了什么"，不描述"怎么做"）
 *   2) L2 提取 sensor_core 时直接搬走，只改函数前缀
 *
 * device_create_with_groups 比 device_create 多挂一组属性组，
 * 内核在 sysfs 自动建 /sys/class/sensors/temp_sensor/{current,interval_ms}。
 */
static int temp_sensor_cdev_register(struct temp_sensor_data *data,
				  struct i2c_client *client,
				  dev_t devt, struct class *class)
{
	struct device *dev;
	int ret;

	cdev_init(&data->cdev, &temp_sensor_fops);
	data->cdev.owner = THIS_MODULE;

	ret = cdev_add(&data->cdev, devt, 1);
	if (ret) {
		dev_err(&client->dev, "cdev_add failed: %d\n", ret);
		return ret;
	}

	dev = device_create_with_groups(class, &client->dev, devt, data,
					temp_sensor_groups,
					TEMP_SENSOR_DRV_NAME);
	if (IS_ERR(dev)) {
		ret = PTR_ERR(dev);
		dev_err(&client->dev, "device_create failed: %d\n", ret);
		cdev_del(&data->cdev);
		return ret;
	}

	/* device_create_with_groups 已把 data 设为 dev 的 drvdata，供 sysfs show/store 用 */
	dev_set_drvdata(dev, data);

	return 0;
}

/*
 * temp_sensor_cdev_unregister - 逆序注销字符设备（remove 调用）。
 */
static void temp_sensor_cdev_unregister(struct temp_sensor_data *data,
				     dev_t devt, struct class *class)
{
	device_destroy(class, devt);
	cdev_del(&data->cdev);
}


/* ────────── 第 6 节: i2c 驱动框架 (probe/remove/match) ────────── */

/*
 * temp_sensor_probe - 设备匹配成功后由 i2c 总线调用。
 *
 * 并发: probe 由 i2c 总线串行调用，同一设备不会并发 enter probe。
 *       无需额外加锁。
 *
 * 资源管理: devm_kzalloc 绑定设备生命周期自动释放;
 *           非 devm 资源（cdev）由 remove 逆序清理。
 *           启动采样放在 cdev 注册成功后，失败 goto 逆序回滚。
 */
static int temp_sensor_probe(struct i2c_client *client)
{
	struct temp_sensor_data *data;
	int ret;

	data = devm_kzalloc(&client->dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	data->client = client;
	data->milli_c = -1;		/* 尚无有效采样 */
	data->interval_ms = TEMP_SENSOR_DEFAULT_INTERVAL_MS;
	i2c_set_clientdata(client, data);

	mutex_init(&data->lock);
	init_waitqueue_head(&data->wq);

	ret = temp_sensor_cdev_register(data, client,
				    temp_sensor_devt, temp_sensor_class);
	if (ret)
		return ret;

	/* 启动采样: timer 触发 work，work 里做 I2C 传输 */
	timer_setup(&data->timer, temp_sensor_timer_cb, 0);
	INIT_WORK(&data->work, temp_sensor_work_fn);
	mod_timer(&data->timer, jiffies + msecs_to_jiffies(data->interval_ms));

	dev_info(&client->dev,
		 "probed at addr 0x%02x, /dev/%s ready, interval=%ums\n",
		 client->addr, TEMP_SENSOR_DRV_NAME, data->interval_ms);
	return 0;
}

/*
 * temp_sensor_remove - 设备移除或驱动卸载时由 i2c 总线调用。
 *
 * 注意 Linux 6.8: i2c_driver.remove 返回 void（5.x 返回 int）。
 *
 * 清理顺序（关键）: 先停采样（del_timer_sync 等 timer 回调跑完，
 * cancel_work_sync 等 work 跑完），再注销 cdev——否则 cdev 已删但
 * work 还在访问私有数据会导致 use-after-free。
 */
static void temp_sensor_remove(struct i2c_client *client)
{
	struct temp_sensor_data *data = i2c_get_clientdata(client);

	del_timer_sync(&data->timer);
	cancel_work_sync(&data->work);

	temp_sensor_cdev_unregister(data, temp_sensor_devt, temp_sensor_class);
	dev_info(&client->dev, "removed\n");
}

/*
 * i2c_device_id 表 —— 虚拟环境匹配的钥匙。
 *
 * new_device 的 name 与此表精确字符串比较，区分大小写。
 * 写 "temp_sensor"（下划线）不是 "temp-sensor"（中划线）。
 * 名字不匹配 = probe 不调用 = debug 故事一。
 */
static const struct i2c_device_id temp_sensor_id[] = {
	{ "temp_sensor", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, temp_sensor_id);

#ifdef CONFIG_OF
/* 真实板子走设备树: compatible 字符串匹配。虚拟环境不生效但代码保留。 */
static const struct of_device_id temp_sensor_of_match[] = {
	{ .compatible = "monitor,temp-sensor" },
	{ }
};
MODULE_DEVICE_TABLE(of, temp_sensor_of_match);
#endif

static struct i2c_driver temp_sensor_driver = {
	.driver = {
		.name = TEMP_SENSOR_DRV_NAME,
		.of_match_table = of_match_ptr(temp_sensor_of_match),
	},
	.probe    = temp_sensor_probe,
	.remove   = temp_sensor_remove,
	.id_table = temp_sensor_id,
};


/* ────────── 第 7 节: 模块生命周期 (init/exit) ────────── */

/*
 * 模块级资源: 设备号 + class。
 *
 * 为什么是模块级而非 per-device:
 *   虚拟环境下只有一个传感器实例（0x48），全局管理足够。
 *   L2 sensor_core 会接管这两个资源，届时 init/exit 移到核心层。
 *   L2 迁移时只需: 删这里的 init/exit，改由核心层统一管理。
 *
 * 为什么不用 module_i2c_driver 宏:
 *   需要手动在 i2c 注册前做 alloc_chrdev_region + class_create，
 *   module_i2c_driver 只生成 module_init/module_exit 调 i2c_register_driver，
 *   无法插入额外初始化步骤。
 */
static int __init temp_sensor_init(void)
{
	int ret;

	/* 1) 分配字符设备号 */
	ret = alloc_chrdev_region(&temp_sensor_devt, 0, 1, TEMP_SENSOR_DRV_NAME);
	if (ret) {
		pr_err("alloc_chrdev_region failed: %d\n", ret);
		return ret;
	}

	/*
	 * 2) 创建 sysfs class —— Linux 6.8: class_create(name) 单参数
	 *    (5.x 是双参数 class_create(owner, name))
	 */
	temp_sensor_class = class_create(TEMP_SENSOR_CLASS);
	if (IS_ERR(temp_sensor_class)) {
		ret = PTR_ERR(temp_sensor_class);
		pr_err("class_create failed: %d\n", ret);
		goto err_class;
	}

	/* 3) 注册 i2c 驱动（设备和 class 就绪后才接受匹配） */
	ret = i2c_add_driver(&temp_sensor_driver);
	if (ret) {
		pr_err("i2c_add_driver failed: %d\n", ret);
		goto err_driver;
	}

	pr_info("loaded, major=%d\n", MAJOR(temp_sensor_devt));
	return 0;

err_driver:
	class_destroy(temp_sensor_class);
err_class:
	unregister_chrdev_region(temp_sensor_devt, 1);
	return ret;
}

static void __exit temp_sensor_exit(void)
{
	i2c_del_driver(&temp_sensor_driver);
	class_destroy(temp_sensor_class);
	unregister_chrdev_region(temp_sensor_devt, 1);
	pr_info("unloaded\n");
}

module_init(temp_sensor_init);
module_exit(temp_sensor_exit);


/* ────────── 第 8 节: 许可证与作者 ────────── */

MODULE_LICENSE("GPL");
MODULE_AUTHOR("EdgeSentinel");
MODULE_DESCRIPTION("EdgeSentinel temperature sensor driver");
