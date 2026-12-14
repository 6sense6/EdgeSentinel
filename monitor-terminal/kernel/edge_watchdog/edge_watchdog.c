// SPDX-License-Identifier: GPL-2.0
/*
 * edge_watchdog.c - EdgeSentinel 软件看门狗驱动
 *
 * 内核版本: Linux 6.8（本机虚拟机已核实）
 * 对应正点原子章节: 第 57 章（misc 杂项设备）、第 51 章（内核定时器）
 *
 * L1 范围: misc 设备 + timer 倒计时 + 标准 watchdog ioctl + 超时 panic。
 *
 * 模块名 edge_watchdog：避开内核自带的 watchdog 框架模块（同名会导致
 *   insmod 报 "module is already loaded"）。MODULE_* 元信息一并改名。
 *
 * 设备节点: /dev/watchdog，minor 用 MISC_DYNAMIC_MINOR（动态分配）。
 *   为什么不用标准 WATCHDOG_MINOR=130: 系统自带 watchdog 框架模块已加载，
 *   130 这个 minor 已被占用，写死会撞 minor 冲突（misc_register 失败）。
 *   用 MISC_DYNAMIC_MINOR 让内核分配空闲 minor，节点名仍是 "watchdog"，
 *   用户态打开路径 /dev/watchdog 不变。面试讲点：标准 minor 是对现成
 *    watchdog 工具的「契约」，本机有框架模块占位时退而求其次用动态 minor，
 *   节点名契约保持不变（见 DESIGN.md §4.2）。
 *
 * ============================================================
 * 内部架构（单文件，逻辑分节）:
 *   第 1 节: 头文件与模块元信息
 *   第 2 节: 常量与私有数据结构
 *   第 3 节: 看门狗核心逻辑（超时处理 + 喂狗续期）
 *   第 4 节: 字符设备文件操作 (open/release/ioctl)
 *   第 5 节: 模块生命周期 (init/exit)
 *   第 6 节: 许可证与作者
 * ============================================================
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

/*
 * 驱动私有数据 —— 单例（misc 只注册一个设备，全局一份）。
 *
 * 字段说明:
 *   timeout  当前超时（秒）。喂狗 = 从这一刻起重新倒数 timeout 秒。
 *   timer    超时定时器。到点没喂狗 → 触发超时回调 → panic。
 *   open_lock
 *            互斥锁，保护 open() 的「同一时刻只允许一个持有者」约束。
 *            看门狗是整机资源，多个进程同时打开喂狗会造成「谁关谁负责」
 *            的语义混乱，标准做法是单持有者（open 计数）。
 *   open_cnt 当前打开的引用计数（>0 表示有进程持有）。
 *
 * 并发说明:
 *   - timer 回调在软中断上下文跑，只做「停止自己 + panic」，不碰锁。
 *   - ioctl(喂狗/设超时) 在进程上下文跑，用 mod_timer 续期；
 *     mod_timer 内部自旋锁保证与 timer 回调并发安全。
 *   - open_lock 只保护 open_cnt 的增减（进程上下文），粒度最小。
 */
struct watchdog_data {
	unsigned long timeout;
	struct timer_list timer;
	struct mutex open_lock;
	int open_cnt;
};

static struct watchdog_data wdt;


/* ────────── 第 3 节: 看门狗核心逻辑 ────────── */

/*
 * watchdog_timeout_cb - 超时回调：喂狗超时，系统应复位。
 *
 * 语义（面试讲点，DESIGN.md ADR#5）:
 *   真实硬件看门狗超时 = 复位整机。这里用 panic() 模拟这个语义，
 *   而不是「打印一行日志假装超时了系统其实还活着」——后者不诚实，
 *   面试官一问「超时后系统还在跑，那看门狗有什么用」就露馅。
 *
 * panic 前的清理（面试追问点，DESIGN.md §4.2）:
 *   先 del_timer 停掉自己，避免超时回调再次触发。
 *   注意用非 sync 版 del_timer 而非 del_timer_sync:
 *   本回调运行在 timer 的软中断上下文，del_timer_sync 会等待
 *   回调结束 → 自己等自己 → 死锁。用 del_timer 只做「标记删除」，
 *   不等待，正好安全。
 *
 * 调用上下文: 软中断上下文（TIMER_SOFTIRQ）。
 */
static void watchdog_timeout_cb(struct timer_list *t)
{
	struct watchdog_data *w = from_timer(w, t, timer);

	del_timer(&w->timer);
	pr_emerg("watchdog timeout, system reset triggered\n");
	panic("watchdog: watchdog timeout - system reset triggered");
}

/*
 * watchdog_ping - 喂狗：把超时时间重新推迟 timeout 秒。
 *
 * mod_timer 内部会处理「当前正在别处操作 timer」的并发，
 * 无需额外锁。喂狗就是「告诉看门狗我还活着」。
 */
static void watchdog_ping(struct watchdog_data *w)
{
	mod_timer(&w->timer, jiffies + msecs_to_jiffies(w->timeout * 1000));
}


/* ────────── 第 4 节: 字符设备文件操作 ────────── */

/*
 * watchdog_open - 打开看门狗，同一时刻只允许一个持有者。
 *
 * 为什么单持有者: 看门狗是「喂狗契约」——谁打开谁负责喂。
 *   若两个进程都能开，A 进程关了 fd 但 B 还在喂，责任不清。
 *   标准 watchdog 驱动用 nowayout/open 计数限制单持有者。
 *
 * 返回值: 0 成功；-EBUSY 已有进程持有。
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

	/* 打开即开始计时：不喂狗将在 timeout 秒后 panic */
	watchdog_ping(w);
	return 0;
}

/*
 * watchdog_release - 关闭看门狗。
 *
 * 设计取舍: 关闭时「不停止 timer」——即关闭 fd 后若无人喂狗，
 *   仍会按最后一次喂狗的时刻继续倒数并最终 panic。
 *   这模拟了真实硬件看门狗「关不掉」的特性（硬件狗一旦使能
 *   通常不能软件关闭）。所以 release 只归还持有权，不 del_timer。
 *
 * 若要「软关闭」（关 fd 即停狗），这里应 del_timer；但那样
 * 与「看门狗守护进程崩溃后系统仍应复位」的可靠性目标相悖，
 * 故不关。这是面试可讲的可靠性取舍。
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

/*
 * watchdog_ioctl - 处理标准 watchdog 命令。
 *
 * 支持三类（都是内核 <linux/watchdog.h> 定义的标准命令，
 * 用户态可用现成 watchdog 工具直接测，无需自造 ioctl）:
 *   WDIOC_GETTIMEOUT  读当前超时秒数
 *   WDIOC_SETTIMEOUT  设超时（校验范围后生效，并立即按新值续期）
 *   WDIOC_KEEPALIVE   喂狗（等价 ping 续期）
 *
 * 面试讲点: 用标准命令而非自造 ioctl，体现「遵守内核既有 API
 *   约定」的工程素养；用户态 watchdog 命令零改动即可对接。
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

/*
 * miscdevice 结构 —— misc 框架的核心。
 *
 * 用 misc 而非手写 cdev 三件套（alloc_chrdev_region + cdev_add +
 * device_create）的理由（面试讲点）:
 *   看门狗只有一个设备、且要占标准 minor 130，misc_register 一个
 *   调用就完成「主设备号 10 下的 minor 分配 + cdev 注册 + 设备节点
 *   创建」，比 Day1 手写三件套省一半代码。这正是「能用框架就用
 *   框架，不重复造轮子」——misc 就是为「杂项小设备」准备的糖衣。
 */
static struct miscdevice watchdog_miscdev = {
	.minor = MISC_DYNAMIC_MINOR,   /* 动态分配空闲 minor（避开系统框架占用的 130） */
	.name  = "watchdog",           /* 节点名仍叫 /dev/watchdog */
	.fops  = &watchdog_fops,
};


/* ────────── 第 5 节: 模块生命周期 ────────── */

static int __init watchdog_init(void)
{
	int ret;

	mutex_init(&wdt.open_lock);
	wdt.timeout = WDT_DEFAULT_TIMEOUT;
	wdt.open_cnt = 0;
	timer_setup(&wdt.timer, watchdog_timeout_cb, 0);

	/* misc_register 自动创建 /dev/watchdog（主设备号 10） */
	ret = misc_register(&watchdog_miscdev);
	if (ret) {
		pr_err("misc_register failed: %d\n", ret);
		return ret;
	}

	pr_info("loaded, /dev/watchdog, timeout=%lus\n", wdt.timeout);
	return 0;
}

static void __exit watchdog_exit(void)
{
	/*
	 * 卸载前必须停 timer，否则 timer 回调在模块卸载后触发会
	 * 访问已释放的代码/数据 → 崩溃。del_timer_sync 等回调跑完再返回。
	 * 这里用 sync 版是对的：exit 在进程上下文，不处于 timer 回调内。
	 */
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
