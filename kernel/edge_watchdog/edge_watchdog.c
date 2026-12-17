// SPDX-License-Identifier: GPL-2.0
/**
 * @file edge_watchdog.c
 * @brief EdgeSentinel 软件看门狗驱动
 *
 * 内核版本: Linux 6.8（本机虚拟机已核实）
 *
 * @par 功能
 * 通过 misc 设备提供 /dev/watchdog，用内核定时器实现超时倒计时，
 * 支持标准 watchdog ioctl（读/设超时、喂狗），超时触发 panic 模拟硬件复位。
 *
 * @note 模块名 edge_watchdog：避开内核自带的 watchdog 框架模块（同名会导致
 *       insmod 报 "module is already loaded"）。MODULE_* 元信息一并改名。
 *
 * @note 设备节点: /dev/watchdog，minor 用 MISC_DYNAMIC_MINOR（动态分配）。
 *       为什么不用标准 WATCHDOG_MINOR=130: 系统自带 watchdog 框架模块已加载，
 *       130 这个 minor 已被占用，写死会撞 minor 冲突（misc_register 失败）。
 *       用 MISC_DYNAMIC_MINOR 让内核分配空闲 minor，节点名仍是 "watchdog"，
 *       用户态打开路径 /dev/watchdog 不变。
 *
 * @par 跨文件联动
 *   - user/watchdog_ctl/watchdog_ctl.c: 用户态测试工具，通过标准 WDIOC_*
 *     ioctl 与本驱动的 watchdog_ioctl() 交互（喂狗/设超时/读超时）。
 *   - <linux/watchdog.h>: 本驱动使用的 WDIOC_* 命令与 watchdog_info 定义
 *     均来自内核此头文件，故用户态可直接用现成 watchdog 工具对接。
 *
 * @par 文件内分节（单文件，逻辑分节）
 *   - 第 1 节: 头文件与模块元信息
 *   - 第 2 节: 常量与私有数据结构
 *   - 第 3 节: 看门狗核心逻辑（超时处理 + 喂狗续期）
 *   - 第 4 节: 字符设备文件操作 (open/release/ioctl)
 *   - 第 5 节: 模块生命周期 (init/exit)
 *   - 第 6 节: 许可证与作者
 */

/* ────────── 第 1 节: 头文件与模块元信息 ────────── */

#define pr_fmt(fmt) "edge_watchdog: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>
#include <linux/timer.h>
#include <linux/jiffies.h>
#include <linux/panic.h>

#include <linux/watchdog.h>   /* WDIOC_* 标准 ioctl 命令 + watchdog_info */


/* ────────── 第 2 节: 常量与私有数据结构 ────────── */

/* 默认超时 15s；允许范围 [1, 60]s（ioctl SETTIMEOUT 校验用） */
#define WDT_DEFAULT_TIMEOUT  15u
#define WDT_MIN_TIMEOUT       1u
#define WDT_MAX_TIMEOUT      60u

/**
 * @brief 驱动私有数据 —— 单例（misc 只注册一个设备，全局一份）。
 *
 * @par 并发说明
 *   - timer 回调在软中断上下文跑，只做「停止自己 + panic」，不碰锁。
 *   - ioctl(喂狗/设超时) 在进程上下文跑，用 mod_timer 续期；
 *     mod_timer 内部自旋锁保证与 timer 回调并发安全。
 *   - open_lock 只保护 open_cnt 的增减（进程上下文），粒度最小。
 */
struct watchdog_data {
	unsigned long timeout;       /**< 当前超时（秒）。喂狗 = 从此刻起重新倒数 timeout 秒 */
	struct timer_list timer;     /**< 超时定时器。到点没喂狗 → watchdog_timeout_cb → panic */
	struct mutex open_lock;      /**< 保护 open_cnt，实现「同一时刻只允许一个持有者」约束 */
	int open_cnt;                /**< 当前打开的引用计数（>0 表示有进程持有） */
};

static struct watchdog_data wdt;


/* ────────── 第 3 节: 看门狗核心逻辑 ────────── */

/**
 * @brief 超时回调：喂狗超时，触发系统复位。
 *
 * @param t timer_list，通过 from_timer 反推私有数据
 * @context 软中断上下文（TIMER_SOFTIRQ）。
 * @note 语义（DESIGN.md ADR#5）: 真实硬件看门狗超时 = 复位整机。这里用
 *       panic() 模拟这个语义，而不是「打印一行日志假装超时了系统其实还活着」。
 * @note panic 前先 del_timer 停掉自己，避免超时回调再次触发。用非 sync 版
 *       del_timer 而非 del_timer_sync: 本回调运行在 timer 的软中断上下文，
 *       del_timer_sync 会等待回调结束 → 自己等自己 → 死锁。用 del_timer
 *       只做「标记删除」，不等待，正好安全。
 */
static void watchdog_timeout_cb(struct timer_list *t)
{
	struct watchdog_data *w = from_timer(w, t, timer);

	del_timer(&w->timer);
	pr_emerg("watchdog timeout, system reset triggered\n");
	panic("watchdog: watchdog timeout - system reset triggered");
}

/**
 * @brief 喂狗：把超时时间重新推迟 timeout 秒。
 *
 * @param w 私有数据
 * @note mod_timer 内部处理「当前正在别处操作 timer」的并发，无需额外锁。
 *       喂狗 = 告诉看门狗"我还活着"。
 * @see watchdog_open(), watchdog_ioctl() —— 喂狗调用方。
 */
static void watchdog_ping(struct watchdog_data *w)
{
	mod_timer(&w->timer, jiffies + msecs_to_jiffies(w->timeout * 1000));
}


/* ────────── 第 4 节: 字符设备文件操作 ────────── */

/**
 * @brief 打开看门狗，同一时刻只允许一个持有者。
 *
 * @param inode 设备 inode
 * @param filp  打开的文件
 * @return 0 成功；-EBUSY 已有进程持有。
 * @context 进程上下文。
 * @note 为什么单持有者: 看门狗是「喂狗契约」——谁打开谁负责喂。
 *       若两个进程都能开，A 进程关了 fd 但 B 还在喂，责任不清。
 *       标准 watchdog 驱动用 nowayout/open 计数限制单持有者。
 * @note 打开即开始计时：不喂狗将在 timeout 秒后 panic。
 */
static int watchdog_open(struct inode *inode, struct file *filp)
{
	struct watchdog_data *w = &wdt;

	mutex_lock(&w->open_lock);
	if (w->open_cnt > 0) {
		mutex_unlock(&w->open_lock);
		return -EBUSY;
	}
	w->open_cnt++;
	mutex_unlock(&w->open_lock);

	filp->private_data = w;

	watchdog_ping(w);
	return 0;
}

/**
 * @brief 关闭看门狗。
 *
 * @param inode 设备 inode
 * @param filp  打开的文件
 * @return 0 成功。
 * @context 进程上下文。
 * @note 设计取舍: 关闭时「不停止 timer」——即关闭 fd 后若无人喂狗，
 *       仍会按最后一次喂狗的时刻继续倒数并最终 panic。这模拟了真实硬件
 *       看门狗「关不掉」的特性（硬件狗一旦使能通常不能软件关闭）。
 *       所以 release 只归还持有权，不 del_timer。
 *       若要「软关闭」（关 fd 即停狗）应 del_timer；但那样与「看门狗守护
 *       进程崩溃后系统仍应复位」的可靠性目标相悖，故不关。
 */
static int watchdog_release(struct inode *inode, struct file *filp)
{
	struct watchdog_data *w = filp->private_data;

	mutex_lock(&w->open_lock);
	w->open_cnt--;
	mutex_unlock(&w->open_lock);

	filp->private_data = NULL;
	return 0;
}

/**
 * @brief 处理标准 watchdog 命令。
 *
 * @param filp 打开的文件
 * @param cmd  ioctl 命令
 * @param arg  用户态参数
 * @return 0 成功；-EFAULT/-EINVAL/-ENOTTY 失败。
 * @context 进程上下文。
 * @note 支持三类（均为内核 <linux/watchdog.h> 定义的标准命令，用户态可用
 *       现成 watchdog 工具直接测，无需自造 ioctl）:
 *        - WDIOC_GETTIMEOUT  读当前超时秒数
 *        - WDIOC_SETTIMEOUT  设超时（校验范围后生效，并立即按新值续期）
 *        - WDIOC_KEEPALIVE   喂狗（等价 ping 续期）
 * @see user/watchdog_ctl/watchdog_ctl.c —— 通过 WDIOC_* 调用本函数。
 */
static long watchdog_ioctl(struct file *filp, unsigned int cmd,
			   unsigned long arg)
{
	struct watchdog_data *w = filp->private_data;
	int timeout;
	int ret = 0;

	switch (cmd) {
	case WDIOC_GETTIMEOUT:
		/* 读超时，返回秒数给用户态 */
		if (put_user((int)w->timeout, (int __user *)arg))
			return -EFAULT;
		break;

	case WDIOC_SETTIMEOUT:
		if (get_user(timeout, (int __user *)arg))
			return -EFAULT;
		if (timeout < WDT_MIN_TIMEOUT || timeout > WDT_MAX_TIMEOUT)
			return -EINVAL;
		w->timeout = timeout;
		/* 设新超时后立即按新值续期，语义一致 */
		watchdog_ping(w);
		break;

	case WDIOC_KEEPALIVE:
		/* 喂狗：重开倒计时 */
		watchdog_ping(w);
		break;

	default:
		/* 标准 watchdog 驱动对未知命令返回 -ENOTTY */
		ret = -ENOTTY;
		break;
	}

	return ret;
}

static const struct file_operations watchdog_fops = {
	.owner          = THIS_MODULE,
	.open           = watchdog_open,
	.release        = watchdog_release,
	.unlocked_ioctl = watchdog_ioctl,
};

/**
 * @brief miscdevice 结构 —— misc 框架的核心。
 *
 * @note 用 misc 而非手写 cdev 三件套（alloc_chrdev_region + cdev_add +
 *       device_create）的理由: 看门狗只有一个设备，misc_register 一个调用就
 *       完成「主设备号 10 下的 minor 分配 + cdev 注册 + 设备节点创建」，比手写
 *       三件套省一半代码。misc 就是为「杂项小设备」准备的框架。
 */
static struct miscdevice watchdog_miscdev = {
	.minor = MISC_DYNAMIC_MINOR,   /* 动态分配空闲 minor（避开系统框架占用的 130） */
	.name  = "watchdog",           /* 节点名仍叫 /dev/watchdog */
	.fops  = &watchdog_fops,
};


/* ────────── 第 5 节: 模块生命周期 ────────── */

/**
 * @brief 模块初始化：初始化私有数据、注册 misc 设备。
 *
 * @return 0 成功；负 errno 失败。
 * @context 进程上下文（模块加载）。
 * @note misc_register 自动创建 /dev/watchdog（主设备号 10）。
 */
static int __init watchdog_init(void)
{
	int ret;

	mutex_init(&wdt.open_lock);
	wdt.timeout = WDT_DEFAULT_TIMEOUT;
	wdt.open_cnt = 0;
	timer_setup(&wdt.timer, watchdog_timeout_cb, 0);

	ret = misc_register(&watchdog_miscdev);
	if (ret) {
		pr_err("misc_register failed: %d\n", ret);
		return ret;
	}

	pr_info("loaded, /dev/watchdog, timeout=%lus\n", wdt.timeout);
	return 0;
}

/**
 * @brief 模块卸载：停 timer、注销 misc 设备。
 *
 * @context 进程上下文（模块卸载）。
 * @note 卸载前必须停 timer，否则 timer 回调在模块卸载后触发会访问已释放的
 *       代码/数据 → 崩溃。del_timer_sync 等回调跑完再返回。这里用 sync 版
 *       是对的：exit 在进程上下文，不处于 timer 回调内。
 */
static void __exit watchdog_exit(void)
{
	del_timer_sync(&wdt.timer);
	misc_deregister(&watchdog_miscdev);
	pr_info("unloaded\n");
}

module_init(watchdog_init);
module_exit(watchdog_exit);


/* ────────── 第 6 节: 许可证与作者 ────────── */

MODULE_LICENSE("GPL");
MODULE_AUTHOR("EdgeSentinel");
MODULE_DESCRIPTION("EdgeSentinel software watchdog driver (misc + timer + panic)");
