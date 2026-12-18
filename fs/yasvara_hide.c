// SPDX-License-Identifier: GPL-2.0
/*
 * Switches for the app-view hide filters (mountinfo/mounts/statmount, maps/smaps).
 *
 * /sys/kernel/yasvara_hide/akar  bit 0 = module mounts, bit 1 = Zygisk (written by rootd)
 * /sys/kernel/yasvara_hide/kait  0/1 = Xposed modules enabled (written by system_server)
 *
 * A writable overlay latches the mounts filter on for the rest of the boot. Writers own
 * their source only, so one never clears what another still needs.
 */

#include <linux/backing-file.h>
#include <linux/crc32.h>
#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/jump_label.h>
#include <linux/kobject.h>
#include <linux/kstrtox.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/namei.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/security.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>
#include <linux/yasvara_hide.h>

DEFINE_STATIC_KEY_FALSE(yasvara_hide_mounts_key);
DEFINE_STATIC_KEY_FALSE(yasvara_hide_maps_key);
DEFINE_STATIC_KEY_FALSE(yasvara_shadow_props_key);

struct inode *yasvara_prop_dir_inode;
static struct path yasvara_prop_dir_path;
static bool yasvara_prop_dir_pinned;
static const struct cred *yasvara_props_cred;

#define AKAR_MOUNTS	0x1
#define AKAR_MAPS	0x2

static DEFINE_MUTEX(yasvara_hide_lock);
static unsigned int akar_bits;
static bool kait_on;
static bool overlay_latched;
static bool props_on;

static void yasvara_hide_set(struct static_key_false *key, bool on)
{
	if (on)
		static_branch_enable(key);
	else
		static_branch_disable(key);
}

static void yasvara_hide_apply_locked(void)
{
	yasvara_hide_set(&yasvara_hide_mounts_key,
			 overlay_latched || (akar_bits & AKAR_MOUNTS));
	yasvara_hide_set(&yasvara_hide_maps_key,
			 kait_on || (akar_bits & AKAR_MAPS));
}

static void yasvara_hide_latch_work(struct work_struct *w)
{
	mutex_lock(&yasvara_hide_lock);
	overlay_latched = true;
	yasvara_hide_apply_locked();
	mutex_unlock(&yasvara_hide_lock);
}

static DECLARE_WORK(yasvara_hide_latch, yasvara_hide_latch_work);

/* Called under mount locks: text patching takes cpus_read_lock, so defer it. */
void yasvara_hide_latch_mounts(void)
{
	if (!READ_ONCE(overlay_latched))
		schedule_work(&yasvara_hide_latch);
}

static ssize_t akar_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%u\n", READ_ONCE(akar_bits));
}

static ssize_t akar_store(struct kobject *k, struct kobj_attribute *a,
			  const char *buf, size_t len)
{
	unsigned int v;
	int err = kstrtouint(buf, 0, &v);

	if (err)
		return err;
	if (v & ~(AKAR_MOUNTS | AKAR_MAPS))
		return -EINVAL;
	mutex_lock(&yasvara_hide_lock);
	WRITE_ONCE(akar_bits, v);
	yasvara_hide_apply_locked();
	mutex_unlock(&yasvara_hide_lock);
	return len;
}

static ssize_t kait_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%d\n", READ_ONCE(kait_on));
}

static ssize_t kait_store(struct kobject *k, struct kobj_attribute *a,
			  const char *buf, size_t len)
{
	bool v;
	int err = kstrtobool(buf, &v);

	if (err)
		return err;
	mutex_lock(&yasvara_hide_lock);
	WRITE_ONCE(kait_on, v);
	yasvara_hide_apply_locked();
	mutex_unlock(&yasvara_hide_lock);
	return len;
}

static ssize_t props_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%d\n", READ_ONCE(props_on));
}

static ssize_t props_store(struct kobject *k, struct kobj_attribute *a,
			   const char *buf, size_t len)
{
	bool v;
	int err = kstrtobool(buf, &v);

	if (err)
		return err;
	mutex_lock(&yasvara_hide_lock);
	if (v) {
		const struct cred *old_pcred;

		if (!yasvara_prop_dir_pinned) {
			struct path p;

			err = kern_path("/dev/__properties__", LOOKUP_FOLLOW, &p);
			if (err) {
				mutex_unlock(&yasvara_hide_lock);
				return err;
			}
			yasvara_prop_dir_path = p;
			yasvara_prop_dir_pinned = true;
			WRITE_ONCE(yasvara_prop_dir_inode, d_inode(p.dentry));
		}
		old_pcred = yasvara_props_cred;
		rcu_assign_pointer(yasvara_props_cred, get_cred(current_cred()));
		WRITE_ONCE(props_on, true);
		yasvara_hide_set(&yasvara_shadow_props_key, true);
		if (old_pcred) {
			synchronize_rcu();
			put_cred(old_pcred);
		}
	} else {
		const struct cred *old_pcred;

		WRITE_ONCE(props_on, false);
		yasvara_hide_set(&yasvara_shadow_props_key, false);
		old_pcred = yasvara_props_cred;
		rcu_assign_pointer(yasvara_props_cred, NULL);
		if (yasvara_prop_dir_pinned)
			WRITE_ONCE(yasvara_prop_dir_inode, NULL);
		synchronize_rcu();
		if (old_pcred)
			put_cred(old_pcred);
		if (yasvara_prop_dir_pinned) {
			path_put(&yasvara_prop_dir_path);
			yasvara_prop_dir_pinned = false;
		}
	}
	mutex_unlock(&yasvara_hide_lock);
	return len;
}

/* 0600: init hands them to their writers (root:root akar/props, system:system kait). */
static struct kobj_attribute akar_attr = __ATTR(akar, 0600, akar_show, akar_store);
static struct kobj_attribute kait_attr = __ATTR(kait, 0600, kait_show, kait_store);
static struct kobj_attribute props_attr = __ATTR(props, 0600, props_show, props_store);

static struct attribute *yasvara_hide_attrs[] = {
	&akar_attr.attr,
	&kait_attr.attr,
	&props_attr.attr,
	NULL,
};

static const struct attribute_group yasvara_hide_group = {
	.attrs = yasvara_hide_attrs,
};

static int __init yasvara_hide_init(void)
{
	struct kobject *kobj = kobject_create_and_add("yasvara_hide", kernel_kobj);

	if (!kobj)
		return -ENOMEM;
	return sysfs_create_group(kobj, &yasvara_hide_group);
}
late_initcall(yasvara_hide_init);

bool yasvara_should_hide_path_slow(const struct path *path, int open_flag, bool is_open)
{
	char buf[256];
	char *resolved;
	u8 kind;

	resolved = d_path(path, buf, sizeof(buf));
	if (IS_ERR(resolved))
		return false;
	kind = yasvara_match_hidden_path(resolved);
	if (kind == YASVARA_HIDE_PATH_NONE)
		return false;
	if (kind == YASVARA_HIDE_PATH_KAIT_IDLE && yasvara_hide_maps_on())
		return false;
	if (kind == YASVARA_HIDE_PATH_ADB)
		return true;
	if (is_open) {
		/* Write/create/truncate opens fall through to the real file and real error. */
		if (open_flag & (O_WRONLY | O_RDWR | O_CREAT | O_TMPFILE | O_TRUNC | O_EXCL))
			return false;
	}
	return true;
}

u8 yasvara_classify_hide_dir_slow(const struct path *path)
{
	char buf[256];
	char *resolved;

	resolved = d_path(path, buf, sizeof(buf));
	if (IS_ERR(resolved))
		return YASVARA_DIR_NONE;
	return yasvara_classify_hide_dir_path(resolved);
}

#ifdef CONFIG_SECURITY_SELINUX
static bool zygote_sids_ready;
static u32 sid_zygote;
static u32 sid_webview_zygote;
static u32 sid_zygote_next;

/*
 * Before the policy loads, SELinux maps every context to SECINITSID_KERNEL and reports
 * success, so a SID only counts once it converts back to the exact context.
 */
static u32 yasvara_lookup_sid(const char *ctx, u32 len)
{
	u32 sid = 0;
	char *back = NULL;
	u32 back_len = 0;
	bool ok;

	if (security_secctx_to_secid(ctx, len, &sid) || !sid)
		return 0;
	if (security_secid_to_secctx(sid, &back, &back_len))
		return 0;
	ok = back_len >= len && !memcmp(back, ctx, len) &&
	     (back_len == len || back[len] == '\0');
	security_release_secctx(back, back_len);
	return ok ? sid : 0;
}

#define YASVARA_SID(ctx) yasvara_lookup_sid(ctx, sizeof(ctx) - 1)

static void yasvara_init_zygote_sids(void)
{
	u32 z, wz, zn;

	mutex_lock(&yasvara_hide_lock);
	if (READ_ONCE(zygote_sids_ready)) {
		mutex_unlock(&yasvara_hide_lock);
		return;
	}
	z = YASVARA_SID("u:r:zygote:s0");
	if (z) {
		wz = YASVARA_SID("u:r:webview_zygote:s0");
		zn = YASVARA_SID("u:r:zygote_next:s0");
		WRITE_ONCE(sid_zygote, z);
		WRITE_ONCE(sid_webview_zygote, wz);
		WRITE_ONCE(sid_zygote_next, zn);
		smp_store_release(&zygote_sids_ready, true);
	}
	mutex_unlock(&yasvara_hide_lock);
}

bool yasvara_is_zygote_or_child_slow(void)
{
	u32 z, wz, zn;
	u32 cur_sid = 0, parent_sid = 0;
	struct task_struct *parent;

	if (unlikely(!smp_load_acquire(&zygote_sids_ready))) {
		yasvara_init_zygote_sids();
		if (!smp_load_acquire(&zygote_sids_ready))
			return false;
	}

	z = READ_ONCE(sid_zygote);
	wz = READ_ONCE(sid_webview_zygote);
	zn = READ_ONCE(sid_zygote_next);

	security_current_getsecid_subj(&cur_sid);
	if (yasvara_sid_matches_zygote(cur_sid, z, wz, zn))
		return true;

	rcu_read_lock();
	parent = rcu_dereference(current->real_parent);
	if (parent)
		security_task_getsecid_obj(parent, &parent_sid);
	rcu_read_unlock();

	return yasvara_sid_matches_zygote(parent_sid, z, wz, zn);
}
#else
bool yasvara_is_zygote_or_child_slow(void)
{
	return false;
}
#endif

/*
 * Transparent shadow /dev/__properties__ backing-file proxy for app UIDs.
 * Keeps real dentry/inode/f_path/xattr/mtime untouched while serving compacted,
 * zero-hole sanitized prop_area bytes for both mmap() and pread64()/read().
 */
#define YASVARA_SHADOW_PROP_DIR "/data/misc/yasvara_root/props"

static ssize_t yasvara_shadow_prop_read_iter(struct kiocb *iocb,
					     struct iov_iter *iter)
{
	struct file *backing = iocb->ki_filp->private_data;
	struct backing_file_ctx ctx = {
		.cred = backing->f_cred,
		.user_file = iocb->ki_filp,
	};

	return backing_file_read_iter(backing, iter, iocb, 0, &ctx);
}

static ssize_t yasvara_shadow_prop_splice_read(struct file *in, loff_t *ppos,
					       struct pipe_inode_info *pipe,
					       size_t len, unsigned int flags)
{
	struct file *backing = in->private_data;
	struct backing_file_ctx ctx = {
		.cred = backing->f_cred,
		.user_file = in,
	};

	return backing_file_splice_read(backing, ppos, pipe, len, flags, &ctx);
}

static int yasvara_shadow_prop_mmap(struct file *file,
				    struct vm_area_struct *vma)
{
	struct file *backing = file->private_data;
	struct backing_file_ctx ctx = {
		.cred = backing->f_cred,
		.user_file = file,
	};

	return backing_file_mmap(backing, vma, &ctx);
}

static int yasvara_shadow_prop_release(struct inode *inode, struct file *file)
{
	struct file *backing = file->private_data;

	if (backing)
		fput(backing);
	return 0;
}

static const struct file_operations yasvara_shadow_prop_fops = {
	.llseek		= generic_file_llseek,
	.read_iter	= yasvara_shadow_prop_read_iter,
	.splice_read	= yasvara_shadow_prop_splice_read,
	.mmap		= yasvara_shadow_prop_mmap,
	.release	= yasvara_shadow_prop_release,
};

static bool yasvara_current_is_rkp_mfg_exempt(void)
{
	char cmd[128];
	int n;
	char *colon;

	n = get_cmdline(current, cmd, sizeof(cmd) - 1);
	if (n <= 0)
		return false;
	cmd[n] = '\0';
	colon = strchr(cmd, ':');
	if (colon)
		*colon = '\0';

	if (!strcmp(cmd, "com.google.android.gms") ||
	    !strncmp(cmd, "com.google.android.gms.", 23) ||
	    !strcmp(cmd, "com.google.android.gsf") ||
	    !strncmp(cmd, "com.google.process.g", 20) ||
	    !strcmp(cmd, "com.android.vending") ||
	    !strncmp(cmd, "com.android.vending.", 20) ||
	    !strncmp(cmd, "com.android.camera", 18) ||
	    !strncmp(cmd, "com.google.android.GoogleCamera", 31) ||
	    !strncmp(cmd, "com.google.android.cameralite", 29) ||
	    !strncmp(cmd, "com.google.android.apps.cameralite", 34) ||
	    !strcmp(cmd, "com.android.rkpdapp") ||
	    !strcmp(cmd, "org.yasvara.laras") ||
	    !strcmp(cmd, "com.google.android.apps.photos") ||
	    !strcmp(cmd, "com.snapchat.android"))
		return true;
	return false;
}

#define YASVARA_SHADOW_PROP_LEN_MASK \
	((1ULL << 12) | (1ULL << 13) | (1ULL << 14) | (1ULL << 16) | \
	 (1ULL << 17) | (1ULL << 18) | (1ULL << 19) | (1ULL << 20) | \
	 (1ULL << 22) | (1ULL << 25) | (1ULL << 27))

static bool yasvara_prop_area_is_shadowed(const char *name, bool *supports_rkp)
{
	const char *t;
	size_t len, tlen;

	*supports_rkp = false;
	len = strlen(name);
	if (len < 11 + 12 || len > 11 + 27)
		return false;
	tlen = len - 11;
	if (!(YASVARA_SHADOW_PROP_LEN_MASK & (1ULL << tlen)))
		return false;
	if (get_unaligned_le64(name) !=
		    YASVARA_LE64('u', ':', 'o', 'b', 'j', 'e', 'c', 't') ||
	    name[8] != '_' || name[9] != 'r' || name[10] != ':')
		return false;
	t = name + 11;

#if IS_BUILTIN(CONFIG_CRC32)
	/*
	 * Hardware CRC32C fast-path on ARM64 (arch/arm64/lib/crc32.S patches
	 * __crc32c_le via alternative_if_not ARM64_HAS_CRC32). Every case
	 * verifies exact length + memcmp to guarantee zero false positives.
	 */
	switch (__crc32c_le(0U, (const unsigned char *)t, tlen)) {
	case 0x64016ab7U:
		if (tlen == 13 && memcmp(t, "build_prop:s0", 13) == 0) {
			*supports_rkp = true;
			return true;
		}
		return false;
	case 0xd1f909a2U:
		if (tlen == 20 && memcmp(t, "build_vendor_prop:s0", 20) == 0) {
			*supports_rkp = true;
			return true;
		}
		return false;
	case 0xf908a41bU:
		if (tlen == 17 && memcmp(t, "build_odm_prop:s0", 17) == 0) {
			*supports_rkp = true;
			return true;
		}
		return false;
	case 0x80d9b1d7U:
		if (tlen == 25 && memcmp(t, "build_attestation_prop:s0", 25) == 0) {
			*supports_rkp = true;
			return true;
		}
		return false;
	case 0xdf95b390U:
		return tlen == 18 && memcmp(t, "bootloader_prop:s0", 18) == 0;
	case 0xea3a2faeU:
		return tlen == 16 && memcmp(t, "boottime_prop:s0", 16) == 0;
	case 0xa407bc44U:
		return tlen == 14 && memcmp(t, "system_prop:s0", 14) == 0;
	case 0x766b61beU:
		return tlen == 13 && memcmp(t, "shell_prop:s0", 13) == 0;
	case 0x1e7a78c6U:
		return tlen == 19 && memcmp(t, "system_adbd_prop:s0", 19) == 0;
	case 0x90f80261U:
		return tlen == 19 && memcmp(t, "vold_status_prop:s0", 19) == 0;
	case 0xc6abf7f2U:
		return tlen == 18 && memcmp(t, "vendor_usb_prop:s0", 18) == 0;
	case 0xf44866c6U:
		return tlen == 19 && memcmp(t, "usb_control_prop:s0", 19) == 0;
	case 0xffa3bb58U:
		return tlen == 19 && memcmp(t, "ffs_control_prop:s0", 19) == 0;
	case 0x2e58b1d6U:
		return tlen == 27 && memcmp(t, "init_service_status_prop:s0", 27) == 0;
	case 0xf62a3439U:
		return tlen == 22 && memcmp(t, "init_svc_debug_prop:s0", 22) == 0;
	case 0x489e62fdU:
		return tlen == 12 && memcmp(t, "adbd_prop:s0", 12) == 0;
	default:
		return false;
	}
#else
	switch (tlen) {
	case 12:
		return memcmp(t, "adbd_prop:s0", 12) == 0;
	case 13:
		if (memcmp(t, "build_prop:s0", 13) == 0) {
			*supports_rkp = true;
			return true;
		}
		return memcmp(t, "shell_prop:s0", 13) == 0;
	case 14:
		return memcmp(t, "system_prop:s0", 14) == 0;
	case 16:
		return memcmp(t, "boottime_prop:s0", 16) == 0;
	case 17:
		if (memcmp(t, "build_odm_prop:s0", 17) == 0) {
			*supports_rkp = true;
			return true;
		}
		return false;
	case 18:
		return memcmp(t, "bootloader_prop:s0", 18) == 0 ||
		       memcmp(t, "vendor_usb_prop:s0", 18) == 0;
	case 19:
		return memcmp(t, "system_adbd_prop:s0", 19) == 0 ||
		       memcmp(t, "vold_status_prop:s0", 19) == 0 ||
		       memcmp(t, "usb_control_prop:s0", 19) == 0 ||
		       memcmp(t, "ffs_control_prop:s0", 19) == 0;
	case 20:
		if (memcmp(t, "build_vendor_prop:s0", 20) == 0) {
			*supports_rkp = true;
			return true;
		}
		return false;
	case 22:
		return memcmp(t, "init_svc_debug_prop:s0", 22) == 0;
	case 25:
		if (memcmp(t, "build_attestation_prop:s0", 25) == 0) {
			*supports_rkp = true;
			return true;
		}
		return false;
	case 27:
		return memcmp(t, "init_service_status_prop:s0", 27) == 0;
	default:
		return false;
	}
#endif
}

static struct file *yasvara_open_shadow_backing(const struct path *user_path,
						const char *shadow_name)
{
	struct path shadow_path;
	struct file *backing = NULL;
	const struct cred *pcred, *old_cred;
	int err;

	rcu_read_lock();
	pcred = rcu_dereference(yasvara_props_cred);
	if (pcred)
		pcred = get_cred_rcu(pcred);
	rcu_read_unlock();
	if (!pcred)
		return NULL;

	old_cred = override_creds(pcred);
	err = kern_path(shadow_name, LOOKUP_FOLLOW, &shadow_path);
	if (!err) {
		if (d_is_reg(shadow_path.dentry)) {
			struct file *f = backing_file_open(user_path,
							   O_RDONLY | O_CLOEXEC,
							   &shadow_path,
							   pcred);
			if (!IS_ERR(f))
				backing = f;
		}
		path_put(&shadow_path);
	}
	revert_creds(old_cred);
	put_cred(pcred);
	return backing;
}

void yasvara_attach_shadow_prop_slow(struct file *file)
{
	struct name_snapshot name;
	char path_buf[192];
	bool supports_rkp = false;
	struct file *backing = NULL;

	if (!file->f_op || file->f_op->release || file->private_data)
		return;

	take_dentry_name_snapshot(&name, file->f_path.dentry);
	if (!yasvara_prop_area_is_shadowed(name.name.name, &supports_rkp)) {
		release_dentry_name_snapshot(&name);
		return;
	}

	if (supports_rkp && !yasvara_current_is_rkp_mfg_exempt()) {
		if (snprintf(path_buf, sizeof(path_buf), "%s/%s.rkp",
			     YASVARA_SHADOW_PROP_DIR, name.name.name) < (int)sizeof(path_buf))
			backing = yasvara_open_shadow_backing(&file->f_path, path_buf);
	}
	if (!backing) {
		if (snprintf(path_buf, sizeof(path_buf), "%s/%s",
			     YASVARA_SHADOW_PROP_DIR, name.name.name) < (int)sizeof(path_buf))
			backing = yasvara_open_shadow_backing(&file->f_path, path_buf);
	}
	release_dentry_name_snapshot(&name);

	if (!backing)
		return;

	file->private_data = backing;
	file->f_op = &yasvara_shadow_prop_fops;
}
