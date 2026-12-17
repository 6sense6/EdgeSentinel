// SPDX-License-Identifier: GPL-2.0
/**
 * @file temp_sensor.c
 * @brief EdgeSentinel 温度传感器驱动
 *
 * 内核版本: Linux 6.8（本机虚拟机已核实）
 *
 * @par 功能
 * 通过 I2C 总线周期性采样温度寄存器，结果缓存在私有数据里，向用户态提供：
 *   - 字符设备 /dev/temp_sensor（阻塞/非阻塞 read + poll）
 *   - sysfs 属性 /sys/class/sensors/temp_sensor/{temp, interval_ms}
 *
 * @par 采样模型
 * timer→work 两段式。timer 回调（软中断上下文）只做 schedule_work + 重调度；
 * 真正的 I2C 读放在 work 回调（进程上下文）里完成，见 temp_sensor_timer_cb()
 * 与 temp_sensor_work_fn()。
 *
 * @par 设备实例化
 * @code
 *   echo temp_sensor 0x48 | sudo tee /sys/bus/i2c/devices/i2c-0/new_device
 * @endcode
 * 驱动以 i2c_device_id 名 "temp_sensor" 匹配；真实板子走 DT compatible（代码同时保留）。
 *
 * @par 跨文件联动
 *   - include/temp_reading.h: read() 返回的 struct temp_reading 由此头文件定义，
 *     内核/用户态共用，是本驱动的用户态 ABI。
 *   - user/collector/collector.c 的 collect_thread(): 通过 epoll 监听本设备的
 *     .poll 唤醒，消费 read() 读出的采样。本驱动的 .poll 用 has_new 标志保证
 *     "一条采样只被消费一次"，避免 collector 电平触发空转。
 *
 * @par 文件内分节（单文件，非多文件）
 *   - 第 1 节: 头文件与模块元信息
 *   - 第 2 节: 常量与数据结构
 *   - 第 3 节: 传感器 I/O 层
 *   - 第 4 节: 字符设备文件操作 (fops)
 *   - 第 5 节: 字符设备注册/注销工具函数
 *   - 第 6 节: i2c 驱动框架 (probe/remove/match)
 *   - 第 7 节: 模块生命周期 (init/exit)
 *   - 第 8 节: 许可证与作者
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

/*
 * 采样间隔（毫秒）。默认 500ms，可通过 sysfs interval_ms 修改。
 * 合法范围 [MIN, MAX]，见 interval_ms_store()。
 */
#define TEMP_SENSOR_DEFAULT_INTERVAL_MS  500u
#define TEMP_SENSOR_MIN_INTERVAL_MS      100u
#define TEMP_SENSOR_MAX_INTERVAL_MS      60000u

/**
 * @brief 驱动私有数据 —— 每个匹配到的 i2c 设备一份。
 *
 * 获取方式: i2c_set_clientdata() 写入，i2c_get_clientdata() / dev_get_drvdata() 读取，
 *           open() 里通过 container_of(inode->i_cdev, ..., cdev) 反推。
 *
 * @par 并发保护
 *   - lock: 保护 milli_c / ts_us / has_new / interval_ms，进程上下文持有
 *           （work / read / sysfs store），可睡眠锁。
 *   - wq:   阻塞读等待队列，wait_event / wake_up 自身线程安全，无需额外锁。
 */
struct temp_sensor_data {
	struct i2c_client *client;      /**< 关联的 i2c 设备，I2C 读写用它 */
	struct cdev cdev;               /**< 字符设备，注册到 /dev/temp_sensor */

	struct mutex lock;              /**< 保护采样缓存与采样周期（见 @par 并发保护） */
	wait_queue_head_t wq;           /**< 阻塞读等待队列，read 睡在这里等 wake_up */
	struct timer_list timer;        /**< 采样定时器，软中断上下文只 schedule_work + 重调度 */
	struct work_struct work;        /**< 真正的采样动作（进程上下文，I2C 传输 + 更新缓存） */
	s32 milli_c;                    /**< 最新温度（毫摄氏度），-1 表示尚无有效采样 */
	s64 ts_us;                      /**< 采样时刻（微秒，CLOCK_BOOTTIME，见 ktime_get_boottime） */
	u32 interval_ms;                /**< 采样周期，interval_ms_store 与 work 通过 lock 互斥 */
	int has_new;                    /**< 消费语义标志：work 采到新值置 1，read 读走清 0 */
};

/*
 * 模块级全局资源 —— 在 temp_sensor_init()/temp_sensor_exit() 中创建/销毁。
 * 此处前向定义是因为 temp_sensor_probe()（第 6 节）注册 cdev 时需引用它们。
 * 虚拟环境下只有一个传感器实例（0x48），全局管理足够。
 */
static dev_t temp_sensor_devt;
static struct class *temp_sensor_class;


/* ────────── 第 3 节: 传感器 I/O 层 ────────── */

/**
 * @brief 从 I2C 总线读温度寄存器原值（一个字节）。
 *
 * @param client  目标 i2c 设备
 * @return 寄存器字节值 (0~255)；失败返回负 errno。
 * @context 进程上下文（可睡眠）。
 * @note 由 temp_sensor_work_fn() 调用；read() 不再直接读 I2C，改从缓存读。
 */
static inline int temp_sensor_read_reg(struct i2c_client *client)
{
	int ret;
	/* 从指定 I2C 设备的指定寄存器读取一个字节 */
	ret = i2c_smbus_read_byte_data(client, TEMP_SENSOR_REG_TEMP);
	if (ret < 0)
		dev_err(&client->dev, "I2C read reg 0x%02x failed: %d\n",
			TEMP_SENSOR_REG_TEMP, ret);
	return ret;
}

/**
 * @brief 真正的采样动作（workqueue 进程上下文）：读 I2C → 更新缓存 → 唤醒阻塞读者。
 *
 * @param work  work_struct，通过 container_of 反推私有数据
 * @context 进程上下文（workqueue，由 temp_sensor_timer_cb() 的 schedule_work 触发）。
 * @note 为什么不能放进 timer 回调: timer 运行在软中断上下文（TIMER_SOFTIRQ），
 *       原子上下文禁止睡眠；而 i2c_smbus_read_byte_data() 底层会持 adapter mutex、
 *       可能因 clock stretching 而睡眠。两段式把"何时采"(timer)与"怎么采"(work)
 *       分开，缓存读写都在进程上下文，统一用 mutex 保护，无需 spinlock。ADR#2。
 * @note 读失败时保留旧缓存，不唤醒、不更新。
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
	data->ts_us = ktime_to_us(ktime_get_boottime()); /* 打采样时间戳 */
	data->has_new = 1;		/* 采到新值：标记有未消费数据 */
	mutex_unlock(&data->lock);

	/* 唤醒阻塞在 read() 的 wait_event_interruptible */
	wake_up(&data->wq);
}

/**
 * @brief 采样定时器回调，触发一次采样并重调度。
 *
 * @param t  timer_list，通过 from_timer 反推私有数据
 * @context 软中断上下文（TIMER_SOFTIRQ），禁止睡眠、禁止 mutex_lock。
 * @note 只做两件事:
 *       1) schedule_work() 把真正的 I2C 读延后到 work 进程上下文
 *       2) mod_timer() 安排下一次触发
 */
static void temp_sensor_timer_cb(struct timer_list *t)
{
	struct temp_sensor_data *data = from_timer(data, t, timer);
	/* 把 work_struct 提交到系统工作队列，最终调用 temp_sensor_work_fn() */
	schedule_work(&data->work);
	mod_timer(&data->timer, jiffies + msecs_to_jiffies(data->interval_ms));
}


/* ────────── 第 4 节: 字符设备文件操作 (fops) ────────── */

/**
 * @brief 打开设备：从 inode 反推私有数据存入 filp->private_data。
 *
 * @param inode  设备 inode，其 i_cdev 指向 probe 里 cdev_init/cdev_add 注册的 cdev
 * @param filp   打开的文件，保存 private_data 供 read/poll/release 用
 * @return 0 成功。
 * @context 进程上下文。
 */
static int temp_sensor_open(struct inode *inode, struct file *filp)
{
	filp->private_data = container_of(inode->i_cdev,
					   struct temp_sensor_data, cdev);
	return 0;
}

/**
 * @brief 从缓存读最新一次采样，返回一个完整的 struct temp_reading。
 *
 * @param filp  打开的文件，private_data 指向私有数据
 * @param buf   用户态缓冲，接收 struct temp_reading
 * @param count 用户请求的字节数，必须 >= sizeof(struct temp_reading)
 * @param ppos  文件位置（字符设备通常忽略）
 * @return 实际拷贝字节数（固定 sizeof(struct temp_reading)）；失败负 errno。
 * @context 进程上下文（read 系统调用，可睡眠）。
 * @note 不再直接读 I2C，改从缓存读（temp_sensor_work_fn 已采好）。
 *       - 阻塞:   缓存无有效数据时 wait_event_interruptible 睡，等 work 的 wake_up。
 *       - 非阻塞: O_NONBLOCK 且无数据 -> -EAGAIN。
 * @see user/collector/collector.c::collect_thread() —— 本函数的消费方。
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
		if (data->milli_c < 0 || !data->has_new)
			return -EAGAIN;
	} else {
		/*
		 * 阻塞等待: 有"未消费的新采样"则立即返回; 否则睡到 work 唤醒或被信号打断。
		 * 条件在锁外判断，拿到数据后加锁拷贝，保证读到一致的一条。
		 */
		ret = wait_event_interruptible(data->wq,
					       data->milli_c >= 0 && data->has_new);
		if (ret)
			return ret;	/* 被信号打断，返回 -ERESTARTSYS */
	}

	mutex_lock(&data->lock);
	if (data->milli_c < 0 || !data->has_new) {
		/* 被唤醒但尚无新数据（理论上不会发生，防御性检查） */
		mutex_unlock(&data->lock);
		return -EAGAIN;
	}
	rd.milli_c = data->milli_c;
	rd.ts_us = data->ts_us;
	data->has_new = 0;	/* 消费掉这条数据，下次有新采样才再可读 */
	mutex_unlock(&data->lock);

	/*
	 * copy_to_user 必须检查返回值:
	 *   返回非零 = 用户地址非法或缺页不可修复 →
	 *   不能当成功返回，否则用户态读到半截数据或内核数据泄露。ADR#13。
	 */
	if (copy_to_user(buf, &rd, sizeof(rd)))
		return -EFAULT;

	return sizeof(rd);
}

/**
 * @brief 轮询就绪状态，供用户态 poll/epoll 使用。
 *
 * @param filp  打开的文件
 * @param wait  poll 表，poll_wait 把等待队列头注册进去
 * @return POLLIN | POLLRDNORM 有未消费采样；0 无数据。
 * @context 进程上下文。
 * @note 消费语义：仅当 has_new 才返回 POLLIN。若用 milli_c >= 0 判断，
 *       read 读走后缓存仍在，电平触发下用户态（collector 的 epoll）会
 *       反复读到同一条缓存导致空转。
 * @see user/collector/collector.c::collect_thread() —— 通过 epoll 消费本回调。
 */
static __poll_t temp_sensor_poll(struct file *filp, poll_table *wait)
{
	struct temp_sensor_data *data = filp->private_data;
	__poll_t mask = 0;

	poll_wait(filp, &data->wq, wait);

	if (data->has_new)
		mask |= POLLIN | POLLRDNORM;

	return mask;
}

/**
 * @brief 关闭设备：清空 private_data。
 *
 * @param inode 设备 inode
 * @param filp  打开的文件
 * @return 0 成功。
 * @context 进程上下文。
 */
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

/**
 * @brief sysfs 属性 show：返回最新温度（毫摄氏度）。
 *
 * @param dev  设备，dev_get_drvdata 反推私有数据
 * @param attr 属性（未用）
 * @param buf  输出缓冲
 * @return 写入的字节数；-EAGAIN 尚无有效采样。
 * @context 进程上下文。
 * @note 属性名不能用 "current"：它是内核保留宏（asm/current.h 里
 *       #define current get_current()），DEVICE_ATTR_RO(current) 展开时会
 *       被宏替换导致编译错误，故命名 temp。
 * @note 无有效采样时返回 -EAGAIN（0 也可表示 0°C，不能用 0 表达"无数据"）。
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

/**
 * @brief sysfs 属性 show：返回当前采样周期（毫秒）。
 *
 * @param dev  设备
 * @param attr 属性（未用）
 * @param buf  输出缓冲
 * @return 写入的字节数。
 * @context 进程上下文。
 */
static ssize_t interval_ms_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct temp_sensor_data *data = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", data->interval_ms);
}

/**
 * @brief sysfs 属性 store：设置采样周期并立即生效。
 *
 * @param dev   设备
 * @param attr  属性（未用）
 * @param buf   用户写入的字符串，解析为无符号整数
 * @param count 写入字节数
 * @return count 成功；负 errno 失败。
 * @context 进程上下文（sysfs store）。
 * @note 校验范围 [MIN, MAX]，通过后 mod_timer 重调度，与 work 函数通过 lock 互斥。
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

/**
 * @brief 注册字符设备并创建 /dev/temp_sensor + sysfs 属性。
 *
 * @param data   私有数据（含 cdev）
 * @param client i2c 设备（用于日志与 device_create 的 parent）
 * @param devt   已分配的设备号
 * @param class  sysfs class
 * @return 0 成功；负 errno 失败（已逆序清理）。
 * @context 进程上下文（probe 调用）。
 * @note cdev_add / device_create_with_groups 均无 devm 版本，失败需 goto 逆序清理。
 *       独立成函数而非内联在 probe，是为了让 probe 只描述"做了什么"，工具细节放这里。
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

/**
 * @brief 逆序注销字符设备（temp_sensor_remove 调用）。
 *
 * @param data  私有数据
 * @param devt  设备号
 * @param class sysfs class
 * @context 进程上下文。
 */
static void temp_sensor_cdev_unregister(struct temp_sensor_data *data,
				     dev_t devt, struct class *class)
{
	device_destroy(class, devt);
	cdev_del(&data->cdev);
}


/* ────────── 第 6 节: i2c 驱动框架 (probe/remove/match) ────────── */

/**
 * @brief 设备匹配成功后由 i2c 总线调用：分配私有数据、注册 cdev、启动采样。
 *
 * @param client 匹配到的 i2c 设备
 * @return 0 成功；负 errno 失败。
 * @context 进程上下文（i2c 总线串行调用，同一设备不会并发 enter probe，无需加锁）。
 * @note 资源管理: devm_kzalloc 绑定设备生命周期自动释放；
 *       非 devm 资源（cdev）由 temp_sensor_remove 逆序清理。
 *       启动采样放在 cdev 注册成功后，失败 goto 逆序回滚。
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
	data->has_new = 0;		/* 无未消费数据 */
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

/**
 * @brief 设备移除或驱动卸载时由 i2c 总线调用：停采样、注销 cdev。
 *
 * @param client i2c 设备
 * @context 进程上下文。
 * @note Linux 6.8: i2c_driver.remove 返回 void（5.x 返回 int）。
 * @note 清理顺序（关键）: 先停采样（del_timer_sync 等 timer 回调跑完，
 *       cancel_work_sync 等 work 跑完），再注销 cdev——否则 cdev 已删但
 *       work 还在访问私有数据会导致 use-after-free。
 */
static void temp_sensor_remove(struct i2c_client *client)
{
	struct temp_sensor_data *data = i2c_get_clientdata(client);

	del_timer_sync(&data->timer);
	cancel_work_sync(&data->work);

	temp_sensor_cdev_unregister(data, temp_sensor_devt, temp_sensor_class);
	dev_info(&client->dev, "removed\n");
}

/**
 * @brief i2c_device_id 表 —— 虚拟环境匹配的钥匙。
 *
 * new_device 的 name 与此表精确字符串比较，区分大小写。
 * 写 "temp_sensor"（下划线）不是 "temp-sensor"（中划线）；名字不匹配 = probe 不调用。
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

/**
 * @brief 模块初始化：分配设备号、创建 class、注册 i2c 驱动。
 *
 * @return 0 成功；负 errno 失败（goto 逆序清理）。
 * @context 进程上下文（模块加载）。
 * @note 为什么不用 module_i2c_driver 宏: 需要在 i2c 注册前手动做
 *       alloc_chrdev_region + class_create，而 module_i2c_driver 只生成
 *       module_init/module_exit 调 i2c_register_driver，无法插入额外初始化步骤。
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

/**
 * @brief 模块卸载：注销 i2c 驱动、销毁 class、释放设备号。
 *
 * @context 进程上下文（模块卸载）。
 * @note 与 temp_sensor_init 的注册顺序互逆。
 */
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
