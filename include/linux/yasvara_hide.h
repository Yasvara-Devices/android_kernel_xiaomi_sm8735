/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_YASVARA_HIDE_H
#define _LINUX_YASVARA_HIDE_H

#ifdef __KERNEL__
#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/fcntl.h>
#include <linux/fs.h>
#include <linux/limits.h>
#include <linux/path.h>
#include <linux/rcupdate.h>
#include <linux/statfs.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uidgid.h>
#include <linux/unaligned.h>
#include <uapi/linux/magic.h>
#include <uapi/linux/un.h>
#endif

#define YASVARA_LE32(a, b, c, d) \
	((u32)(unsigned char)(a) | ((u32)(unsigned char)(b) << 8) | \
	 ((u32)(unsigned char)(c) << 16) | ((u32)(unsigned char)(d) << 24))

#define YASVARA_LE64(a, b, c, d, e, f, g, h) \
	((u64)YASVARA_LE32(a, b, c, d) | ((u64)YASVARA_LE32(e, f, g, h) << 32))

#ifdef __KERNEL__
#define yasvara_get_unaligned_le32(p) get_unaligned_le32(p)
#define yasvara_get_unaligned_le64(p) get_unaligned_le64(p)
#else
static inline u32 yasvara_get_unaligned_le32(const void *p)
{
	const unsigned char *b = (const unsigned char *)p;

	return (u32)b[0] | ((u32)b[1] << 8) |
	       ((u32)b[2] << 16) | ((u32)b[3] << 24);
}

static inline u64 yasvara_get_unaligned_le64(const void *p)
{
	const unsigned char *b = (const unsigned char *)p;

	return (u64)yasvara_get_unaligned_le32(b) |
	       ((u64)yasvara_get_unaligned_le32(b + 4) << 32);
}
#endif

#define YASVARA_SWAR_LO		0x0101010101010101ULL
#define YASVARA_SWAR_HI		0x8080808080808080ULL
#define YASVARA_SWAR_CASE_BIT	0x2020202020202020ULL

static inline u64 yasvara_swar_has_zero(u64 x)
{
	return (x - YASVARA_SWAR_LO) & ~x & YASVARA_SWAR_HI;
}

static inline u64 yasvara_swar_has_byte(u64 x, unsigned char b)
{
	return yasvara_swar_has_zero(x ^ (YASVARA_SWAR_LO * (u64)b));
}

/* Exact branchless ASCII 'A'..'Z' -> 'a'..'z' across 8 bytes without altering non-letters. */
static inline u64 yasvara_swar_ascii_lower64(u64 w)
{
	u64 lo = w & ~YASVARA_SWAR_HI;
	u64 ge_a = (lo + (YASVARA_SWAR_LO * (0x80U - (u64)'A'))) & YASVARA_SWAR_HI;
	u64 gt_z = (lo + (YASVARA_SWAR_LO * (0x7fU - (u64)'Z'))) & YASVARA_SWAR_HI;
	u64 is_upper = (ge_a & ~gt_z) & ~w;

	return w | (is_upper >> 2);
}

struct yasvara_lit {
	const char *str;
	size_t len;
};

#define YASVARA_LIT(s) { (s), sizeof(s) - 1 }

static inline unsigned char yasvara_ascii_lower(unsigned char c)
{
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static inline bool yasvara_eq_ci_prefix_bounded(const char *s, size_t rem,
						const struct yasvara_lit *lit)
{
	size_t i;

	if (rem < lit->len)
		return false;
	for (i = 0; i < lit->len; i++) {
		unsigned char c = (unsigned char)s[i];

		if (!c || yasvara_ascii_lower(c) != (unsigned char)lit->str[i])
			return false;
	}
	return true;
}

/* Caller guarantees s has at least lit->len readable non-NUL bytes. */
static inline bool yasvara_eq_ci_prefix_exact(const char *s,
					      const struct yasvara_lit *lit)
{
	size_t i = 0;

	for (; i + 8 <= lit->len; i += 8) {
		u64 sw = yasvara_swar_ascii_lower64(yasvara_get_unaligned_le64(s + i));
		u64 lw = yasvara_get_unaligned_le64(lit->str + i);

		if (sw != lw)
			return false;
	}
	for (; i < lit->len; i++) {
		if (yasvara_ascii_lower((unsigned char)s[i]) !=
		    (unsigned char)lit->str[i])
			return false;
	}
	return true;
}

static inline size_t yasvara_strnlen_bounded(const char *s, size_t max_len)
{
#ifdef __KERNEL__
	return strnlen(s, max_len);
#else
	size_t n = 0;

	while (n < max_len && s[n])
		n++;
	return n;
#endif
}

/*
 * Fast single-pass case-insensitive substring matcher with 64-bit SWAR
 * 8B/iter first-char probing (| 0x2020202020202020ULL) and a bitmask
 * (bits 0..25 for 'a'..'z', bit 26 for '/') so non-matching 8-byte chunks
 * skip the marker table in a single branch.
 */
#define YASVARA_SLASH_BIT (1U << 26)

static inline bool yasvara_has_ci_marker_n(const char *s, size_t max_len,
					   const struct yasvara_lit *markers,
					   size_t count, u32 first_mask)
{
	size_t len, i = 0;

	if (!s || !max_len || !first_mask)
		return false;

	len = yasvara_strnlen_bounded(s, max_len);

	for (; i + 8 <= len; i += 8) {
		u64 wl = yasvara_get_unaligned_le64(s + i) | YASVARA_SWAR_CASE_BIT;
		u64 hits = 0;
		u32 fm = first_mask;

		if (fm & YASVARA_SLASH_BIT) {
			hits |= yasvara_swar_has_byte(wl, '/');
			fm &= ~YASVARA_SLASH_BIT;
		}
		while (fm) {
			unsigned int bit = (unsigned int)__builtin_ctz(fm);

			hits |= yasvara_swar_has_byte(wl, (unsigned char)('a' + bit));
			fm &= fm - 1;
		}
		while (hits) {
			unsigned int lane = (unsigned int)(__builtin_ctzll(hits) >> 3);
			size_t pos = i + lane;
			unsigned char c = yasvara_ascii_lower((unsigned char)s[pos]);
			size_t rem = len - pos;
			size_t m;

			hits &= hits - 1;
			for (m = 0; m < count; m++) {
				if ((unsigned char)markers[m].str[0] == c &&
				    rem >= markers[m].len &&
				    yasvara_eq_ci_prefix_exact(s + pos, &markers[m]))
					return true;
			}
		}
	}

	for (; i < len; i++) {
		unsigned char c = yasvara_ascii_lower((unsigned char)s[i]);
		u32 bit;
		size_t m;

		if (c >= 'a' && c <= 'z')
			bit = 1U << (c - 'a');
		else if (c == '/')
			bit = YASVARA_SLASH_BIT;
		else
			continue;

		if (!(first_mask & bit))
			continue;

		for (m = 0; m < count; m++) {
			if ((unsigned char)markers[m].str[0] == c &&
			    len - i >= markers[m].len &&
			    yasvara_eq_ci_prefix_exact(s + i, &markers[m]))
				return true;
		}
	}
	return false;
}

static inline bool yasvara_is_hidden_prop_ctx_name_n(const char *name, size_t len)
{
	const char *t;
	size_t rem;

	if (!name || len < 14 ||
	    yasvara_get_unaligned_le64(name) != YASVARA_LE64('u', ':', 'o', 'b', 'j', 'e', 'c', 't') ||
	    name[8] != '_' || name[9] != 'r' || name[10] != ':')
		return false;
	t = name + 11;
	rem = len - 11;
	if (rem >= 8 &&
	    yasvara_get_unaligned_le64(t) == YASVARA_LE64('y', 'a', 's', 'v', 'a', 'r', 'a', '_'))
		return true;
	switch (rem) {
	case 13:
		return yasvara_get_unaligned_le64(t) ==
			       YASVARA_LE64('l', 'e', 'p', 'a', 's', '_', 'p', 'r') &&
		       yasvara_get_unaligned_le32(t + 8) ==
			       YASVARA_LE32('o', 'p', ':', 's') &&
		       t[12] == '0';
	case 14:
		return yasvara_get_unaligned_le64(t) ==
			       YASVARA_LE64('p', 'e', 'n', 't', 'a', 's', '_', 'p') &&
		       memcmp(t + 8, "rop:s0", 6) == 0;
	case 17:
		if (t[0] == 'a')
			return yasvara_get_unaligned_le64(t) ==
				       YASVARA_LE64('a', 'l', 'i', 'h', '_', 's', 'c', 'a') &&
			       memcmp(t + 8, "n_prop:s0", 9) == 0;
		if (t[0] == 'l')
			return yasvara_get_unaligned_le64(t) ==
				       YASVARA_LE64('l', 'e', 'g', 'a', 'l', '_', 'u', 'r') &&
			       memcmp(t + 8, "l_prop:s0", 9) == 0;
		return false;
	case 19:
		return yasvara_get_unaligned_le64(t) ==
			       YASVARA_LE64('h', 'e', 'n', 't', 'a', 'k', '_', 's') &&
		       memcmp(t + 8, "can_prop:s0", 11) == 0;
	case 22:
		return yasvara_get_unaligned_le64(t) ==
			       YASVARA_LE64('c', 'u', 's', 't', 'o', 'm', '_', 'v') &&
		       memcmp(t + 8, "ersion_prop:s0", 14) == 0;
	default:
		return false;
	}
}

static inline bool yasvara_is_forbidden_vma_exact_len(const char *s, size_t len)
{
	static const struct yasvara_lit vma_markers[] = {
		YASVARA_LIT("xposed"),
		YASVARA_LIT("lsposed"),
		YASVARA_LIT("lsplant"),
		YASVARA_LIT("lspatch"),
		YASVARA_LIT("chsbuffer"),
		YASVARA_LIT("libdobby"),
		YASVARA_LIT("sandhook"),
		YASVARA_LIT("libpine"),
		YASVARA_LIT("yasvara_zygisk"),
		YASVARA_LIT("yasvara_kait"),
		YASVARA_LIT("yasvara-kait"),
	};
	size_t i = 0;

	if (unlikely(!s || len < 6))
		return false;

	/*
	 * Unrolled 64-bit multi-byte SWAR anchor scan (8 positions/iter):
	 * Every marker starts with one of 6 rare 2/3/4-byte prefixes:
	 *   "xp", "lsp", "chs", "libd"/"libp", "san", "yas"
	 * Probing multi-byte anchors eliminates false positives on common system
	 * library names ("libc.so", "libart.so", "linker64", "system", "apex").
	 */
	for (; i + 11 <= len; i += 8) {
		u64 w0 = yasvara_get_unaligned_le64(s + i) | YASVARA_SWAR_CASE_BIT;
		u64 w1 = yasvara_get_unaligned_le64(s + i + 1) | YASVARA_SWAR_CASE_BIT;
		u64 w2 = yasvara_get_unaligned_le64(s + i + 2) | YASVARA_SWAR_CASE_BIT;
		u64 w3 = yasvara_get_unaligned_le64(s + i + 3) | YASVARA_SWAR_CASE_BIT;
		u64 hits =
			(yasvara_swar_has_byte(w0, 'x') & yasvara_swar_has_byte(w1, 'p')) |
			(yasvara_swar_has_byte(w0, 'l') & yasvara_swar_has_byte(w1, 's') &
			 yasvara_swar_has_byte(w2, 'p')) |
			(yasvara_swar_has_byte(w0, 'c') & yasvara_swar_has_byte(w1, 'h') &
			 yasvara_swar_has_byte(w2, 's')) |
			(yasvara_swar_has_byte(w0, 'l') & yasvara_swar_has_byte(w1, 'i') &
			 yasvara_swar_has_byte(w2, 'b') &
			 (yasvara_swar_has_byte(w3, 'd') | yasvara_swar_has_byte(w3, 'p'))) |
			(yasvara_swar_has_byte(w0, 's') & yasvara_swar_has_byte(w1, 'a') &
			 yasvara_swar_has_byte(w2, 'n')) |
			(yasvara_swar_has_byte(w0, 'y') & yasvara_swar_has_byte(w1, 'a') &
			 yasvara_swar_has_byte(w2, 's'));

		while (unlikely(hits)) {
			unsigned int lane = (unsigned int)(__builtin_ctzll(hits) >> 3);
			size_t pos = i + lane;
			unsigned char c = yasvara_ascii_lower((unsigned char)s[pos]);
			size_t rem = len - pos;
			size_t m;

			hits &= hits - 1;
			for (m = 0; m < sizeof(vma_markers) / sizeof(vma_markers[0]); m++) {
				if ((unsigned char)vma_markers[m].str[0] == c &&
				    rem >= vma_markers[m].len &&
				    yasvara_eq_ci_prefix_exact(s + pos, &vma_markers[m]))
					return true;
			}
		}
	}

	/* Tail scan for remaining start positions (at most len - 6 + 1 <= 5 bytes). */
	for (; i + 6 <= len; i++) {
		unsigned char c0 = (unsigned char)s[i] | 0x20;
		unsigned char c1 = (unsigned char)s[i + 1] | 0x20;
		unsigned char c2 = (unsigned char)s[i + 2] | 0x20;
		size_t rem = len - i;
		size_t m;

		if (!((c0 == 'x' && c1 == 'p') ||
		      (c0 == 'l' && ((c1 == 's' && c2 == 'p') || (c1 == 'i' && c2 == 'b'))) ||
		      (c0 == 'c' && c1 == 'h' && c2 == 's') ||
		      (c0 == 's' && c1 == 'a' && c2 == 'n') ||
		      (c0 == 'y' && c1 == 'a' && c2 == 's')))
			continue;

		for (m = 0; m < sizeof(vma_markers) / sizeof(vma_markers[0]); m++) {
			if ((unsigned char)vma_markers[m].str[0] == c0 &&
			    rem >= vma_markers[m].len &&
			    yasvara_eq_ci_prefix_exact(s + i, &vma_markers[m]))
				return true;
		}
	}
	return false;
}

static inline bool yasvara_is_forbidden_vma_str_n(const char *s, size_t max_len)
{
	/*
	 * Do not omit /dev/__properties__/ VMAs from /proc/pid/maps: bionic maps
	 * property areas in Zygote/app mm, and dropping them from maps creates a
	 * VMA hole detectable by mincore + MAP_FIXED_NOREPLACE scans.
	 */
	if (unlikely(!s || max_len < 6))
		return false;
	return yasvara_is_forbidden_vma_exact_len(s, yasvara_strnlen_bounded(s, max_len));
}

static inline bool yasvara_is_forbidden_mount_str_n(const char *s, size_t max_len)
{
	static const struct yasvara_lit mount_markers[] = {
		YASVARA_LIT("/mnt/scratch"),
		YASVARA_LIT("/dev/block/mapper/scratch"),
		YASVARA_LIT("overlayfs_loop"),
		YASVARA_LIT("modules.img"),
		YASVARA_LIT("/data/adb"),
		YASVARA_LIT("/data/misc/yasvara_root"),
		YASVARA_LIT("/misc/yasvara_root"),
		YASVARA_LIT("yasvara_mod"),
		YASVARA_LIT("magisk"),
		YASVARA_LIT("kernelsu"),
		YASVARA_LIT("apatch"),
		YASVARA_LIT("/debug_ramdisk"),
		YASVARA_LIT("/patch_hw"),
		YASVARA_LIT("/dev/meta_hybird_mnt"),
	};
	static const u32 mount_first_mask =
		YASVARA_SLASH_BIT | (1U << ('a' - 'a')) |
		(1U << ('k' - 'a')) | (1U << ('m' - 'a')) |
		(1U << ('o' - 'a')) | (1U << ('y' - 'a'));

	return yasvara_has_ci_marker_n(s, max_len, mount_markers,
				       sizeof(mount_markers) / sizeof(mount_markers[0]),
				       mount_first_mask);
}

static inline bool yasvara_path_is_or_under(const char *path, const char *prefix)
{
	size_t len;

	if (!path || !prefix)
		return false;
	len = strlen(prefix);
	if (strncmp(path, prefix, len) != 0)
		return false;
	return path[len] == '\0' || path[len] == '/';
}

static inline bool yasvara_is_overlay_fstype(const char *fstype)
{
	if (!fstype)
		return false;
	return strcmp(fstype, "overlay") == 0 || strcmp(fstype, "overlayfs") == 0;
}

static inline bool yasvara_should_hide_mount_parts(const char *fstype,
						   const char *mnt_root,
						   const char *target,
						   const char *devname)
{
	if (yasvara_is_overlay_fstype(fstype))
		return true;
	if (fstype && strcmp(fstype, "tmpfs") == 0 &&
	    yasvara_path_is_or_under(target, "/sbin"))
		return true;
	if (yasvara_is_forbidden_mount_str_n(target, 4096))
		return true;
	if (yasvara_is_forbidden_mount_str_n(devname, 4096))
		return true;
	if (yasvara_is_forbidden_mount_str_n(mnt_root, 4096))
		return true;
	/* Bind mounts from /data/adb/... on the /data superblock expose "/adb/..." as mnt_root. */
	if (yasvara_path_is_or_under(mnt_root, "/adb"))
		return true;
	return false;
}

static inline bool yasvara_is_mount_hidden_fast(const char *fstype,
						const char *devname,
						const char *root_name,
						const char *mp_name)
{
	if (yasvara_should_hide_mount_parts(fstype, NULL, NULL, devname))
		return true;
	if (root_name && yasvara_is_forbidden_mount_str_n(root_name, 256))
		return true;
	if (mp_name && yasvara_is_forbidden_mount_str_n(mp_name, 256))
		return true;
	return false;
}

/*
 * Matches current or real_parent SELinux SIDs against cached zygote domains so
 * zygote/webview_zygote/zygote_next and every zygote-forked process (including
 * UID < 10000 system_server/Settings/Phone/Bluetooth) observe the exact same
 * normalized st_dev as apps, preventing linker64 (st_dev, st_ino) double-loads.
 */
static inline bool yasvara_sid_matches_zygote(u32 sid,
					      u32 sid_zygote,
					      u32 sid_webview_zygote,
					      u32 sid_zygote_next)
{
	if (!sid)
		return false;
	return (sid_zygote && sid == sid_zygote) ||
	       (sid_webview_zygote && sid == sid_webview_zygote) ||
	       (sid_zygote_next && sid == sid_zygote_next);
}

static inline bool yasvara_is_system_mount_path(const char *target)
{
	static const char *const system_prefixes[] = {
		"/system",
		"/vendor",
		"/product",
		"/system_ext",
		"/odm",
		"/apex",
		"/system_dlkm",
		"/vendor_dlkm",
	};
	size_t i;

	if (!target)
		return false;
	if (target[0] == '/' && target[1] == '\0')
		return true;

	for (i = 0; i < sizeof(system_prefixes) / sizeof(system_prefixes[0]); i++) {
		if (yasvara_path_is_or_under(target, system_prefixes[i]))
			return true;
	}
	return false;
}

/* Fold dirty/swap counters into clean counters on executable VMAs to preserve Rss totals. */
static inline void yasvara_fold_exec_smap_fields(unsigned long *shared_clean,
						 unsigned long *shared_dirty,
						 unsigned long *private_clean,
						 unsigned long *private_dirty,
						 unsigned long *swap,
						 unsigned long *swap_shared,
						 u64 *pss_dirty,
						 u64 *swap_pss)
{
	*private_clean += *private_dirty;
	*private_dirty = 0;
	*shared_clean += *shared_dirty;
	*shared_dirty = 0;
	*swap = 0;
	*swap_shared = 0;
	*pss_dirty = 0;
	*swap_pss = 0;
}

#ifdef __KERNEL__
#include <linux/jump_label.h>

/*
 * Off until something exists to hide: one patched NOP per mount line / VMA.
 * Sources: /sys/kernel/yasvara_hide/{akar,kait} and a latch on writable overlays.
 */
DECLARE_STATIC_KEY_FALSE(yasvara_hide_mounts_key);
DECLARE_STATIC_KEY_FALSE(yasvara_hide_maps_key);
DECLARE_STATIC_KEY_FALSE(yasvara_shadow_props_key);

extern struct inode *yasvara_prop_dir_inode;

void yasvara_hide_latch_mounts(void);
void yasvara_attach_shadow_prop_slow(struct file *file);

static __always_inline bool yasvara_hide_mounts_on(void)
{
	return static_branch_unlikely(&yasvara_hide_mounts_key);
}

static __always_inline bool yasvara_hide_maps_on(void)
{
	return static_branch_unlikely(&yasvara_hide_maps_key);
}

static __always_inline bool yasvara_shadow_props_on(void)
{
	return static_branch_unlikely(&yasvara_shadow_props_key);
}

static __always_inline bool yasvara_is_app_uid(void)
{
	u32 uid = from_kuid(&init_user_ns, current_uid());

	if (likely(uid < 100000U))
		return uid >= 10000U;
	return (uid % 100000U) >= 10000U;
}

struct vfsmount;
struct mnt_namespace;
struct file;

struct yasvara_mnt_view {
	int mnt_id;
	u64 mnt_id_unique;
	dev_t s_dev;
	bool redirected;
	bool same_root;
};

bool yasvara_is_zygote_or_child_slow(void);
void yasvara_build_visible_gids(struct mnt_namespace *ns,
				int **out_gids, unsigned int *out_nr);
void yasvara_resolve_visible_mount(struct vfsmount *vfsmnt,
				   struct yasvara_mnt_view *out);
void yasvara_resolve_visible_parent(struct vfsmount *vfsmnt,
				    int *parent_id,
				    u64 *parent_id_unique);
dev_t yasvara_resolve_visible_dev_stat(struct vfsmount *vfsmnt,
				       dev_t fallback_dev,
				       bool app_already_checked);

/* Atomic/RCU-safe helper for /proc/<pid>/maps (app UIDs only, never sleeps). */
static __always_inline dev_t yasvara_visible_dev_app(struct vfsmount *vfsmnt,
						     dev_t fallback_dev)
{
	struct yasvara_mnt_view view;

	if (likely(!yasvara_hide_mounts_on() || !yasvara_is_app_uid()))
		return fallback_dev;
	yasvara_resolve_visible_mount(vfsmnt, &view);
	return view.redirected ? view.s_dev : fallback_dev;
}

/* Sleepable syscall-context helper for vfs_fstat() (apps + zygote lineage). */
static __always_inline dev_t yasvara_visible_dev_stat(struct vfsmount *vfsmnt,
						      dev_t fallback_dev)
{
	if (likely(!yasvara_hide_mounts_on()))
		return fallback_dev;
	return yasvara_resolve_visible_dev_stat(vfsmnt, fallback_dev, false);
}

/* Sleepable syscall-context helper for non-app branch of vfs_statx_path(). */
static __always_inline dev_t yasvara_visible_dev_non_app(struct vfsmount *vfsmnt,
							 dev_t fallback_dev)
{
	if (likely(!yasvara_hide_mounts_on()))
		return fallback_dev;
	return yasvara_resolve_visible_dev_stat(vfsmnt, fallback_dev, true);
}
#endif

static inline void yasvara_normalize_kstatfs(struct kstatfs *st, bool is_app)
{
	if (!is_app || !st)
		return;
	if ((unsigned long)st->f_type == (unsigned long)OVERLAYFS_SUPER_MAGIC) {
		st->f_type = (long)EROFS_SUPER_MAGIC_V1;
		st->f_flags |= ST_RDONLY;
		st->f_bfree = 0;
		st->f_bavail = 0;
	}
}

/*
 * Kernel VFS & AF_UNIX hiding (replaces legacy userspace Bionic policy/ADB hooks so inline
 * svc #0 syscalls, relative dirfd lookups, and symlinks are equally covered with zero AVCs).
 */
enum {
	YASVARA_HIDE_PATH_NONE = 0,
	YASVARA_HIDE_PATH_POLICY = 1,
	YASVARA_HIDE_PATH_ADB = 2,
	YASVARA_HIDE_PATH_KAIT_IDLE = 3,
	YASVARA_HIDE_PATH_XBIN = 4,
	YASVARA_HIDE_PATH_USER_CACERT = 5,
	YASVARA_HIDE_PATH_STRONGBOX_VINTF = 6,
};

enum {
	YASVARA_DIR_NONE = 0,
	YASVARA_DIR_DEV_SOCKET = 1,
	YASVARA_DIR_SYSTEM_ROOT = 2,
	YASVARA_DIR_FRAMEWORK = 3,
	YASVARA_DIR_PERMISSIONS = 4,
	YASVARA_DIR_OVERLAY = 5,
	YASVARA_DIR_SELINUX_ETC = 6,
	YASVARA_DIR_SELINUX_FS = 7,
	YASVARA_DIR_SYSTEM_EXT_BIN = 8,
	YASVARA_DIR_SYS_KERNEL = 9,
	YASVARA_DIR_SYSTEM_EXT_LIB64 = 10,
	YASVARA_DIR_SYSTEM_EXT_INIT = 11,
	YASVARA_DIR_DEV_PROPERTIES = 12,
	YASVARA_DIR_ROOT = 13,
	YASVARA_DIR_PRODUCT_SECURITY = 14,
	YASVARA_DIR_USER_CACERTS = 15,
	YASVARA_DIR_ODM_VINTF_MANIFEST = 16,
	YASVARA_DIR_SYSTEM_INIT = 17,
};

static inline bool yasvara_is_system_debug_init_name_n(const char *name, size_t len)
{
	return (len == 19 && memcmp(name, "atrace_userdebug.rc", 19) == 0) ||
	       (len == 17 && memcmp(name, "bootstat-debug.rc", 17) == 0) ||
	       (len == 13 && memcmp(name, "init-debug.rc", 13) == 0);
}

static inline bool yasvara_is_strongbox_vintf_name_n(const char *name, size_t len)
{
	return (len == 55 &&
		memcmp(name, "android.hardware.security.keymint-service.strongbox.xml", 55) == 0) ||
	       (len == 60 &&
		memcmp(name, "android.hardware.security.sharedsecret-service.strongbox.xml", 60) == 0);
}

static inline bool yasvara_str_starts(const char *s, const char *prefix, size_t plen)
{
	return strncmp(s, prefix, plen) == 0;
}

#define YASVARA_STARTS(s, lit) yasvara_str_starts((s), (lit), sizeof(lit) - 1)

static inline bool yasvara_is_adbd_name(const char *name)
{
	return strncmp(name, "adbd", 4) == 0 &&
	       (name[4] == '\0' || strcmp(name + 4, ".secure") == 0);
}

static inline bool yasvara_is_selinux_policy_name_n(const char *name, size_t len)
{
	if (len < 6 ||
	    yasvara_get_unaligned_le32(name) != YASVARA_LE32('p', 'o', 'l', 'i') ||
	    name[4] != 'c' || name[5] != 'y')
		return false;
	return len == 6 || name[6] == '.' || name[6] == '-';
}

static inline u8 yasvara_match_system_ext_rest(const char *rest, size_t rem)
{
	if (rem < 12)
		return YASVARA_HIDE_PATH_NONE;

	switch (rest[0]) {
	case 'f':
		if (rem >= 23 &&
		    yasvara_get_unaligned_le64(rest) ==
			    YASVARA_LE64('f', 'r', 'a', 'm', 'e', 'w', 'o', 'r') &&
		    rest[8] == 'k' && rest[9] == '/') {
			const char *f = rest + 10;
			size_t frem = rem - 10;

			if (frem >= 22 &&
			    yasvara_get_unaligned_le64(f) ==
				    YASVARA_LE64('o', 'r', 'g', '.', 'l', 'i', 'n', 'e') &&
			    memcmp(f + 8, "ageos.platform", 14) == 0)
				return YASVARA_HIDE_PATH_POLICY;
			if (frem >= 13 &&
			    yasvara_get_unaligned_le64(f) ==
				    YASVARA_LE64('y', 'a', 's', 'v', 'a', 'r', 'a', '-') &&
			    yasvara_get_unaligned_le32(f + 8) ==
				    YASVARA_LE32('k', 'a', 'i', 't') &&
			    f[12] == '.')
				return YASVARA_HIDE_PATH_KAIT_IDLE;
			if (frem > 4 &&
			    yasvara_get_unaligned_le32(f) ==
				    YASVARA_LE32('o', 'a', 't', '/') &&
			    strstr(f + 4, "yasvara-kait.") != NULL)
				return YASVARA_HIDE_PATH_KAIT_IDLE;
		}
		return YASVARA_HIDE_PATH_NONE;
	case 'o':
		if (rem >= 15 &&
		    yasvara_get_unaligned_le64(rest) ==
			    YASVARA_LE64('o', 'v', 'e', 'r', 'l', 'a', 'y', '/') &&
		    yasvara_get_unaligned_le32(rest + 8) ==
			    YASVARA_LE32('L', 'i', 'n', 'e') &&
		    rest[12] == 'a' && rest[13] == 'g' && rest[14] == 'e')
			return YASVARA_HIDE_PATH_POLICY;
		return YASVARA_HIDE_PATH_NONE;
	case 'e':
		if (rem > 12 &&
		    yasvara_get_unaligned_le64(rest) ==
			    YASVARA_LE64('e', 't', 'c', '/', 's', 'e', 'l', 'i') &&
		    yasvara_get_unaligned_le32(rest + 8) ==
			    YASVARA_LE32('n', 'u', 'x', '/'))
			return YASVARA_HIDE_PATH_POLICY;
		if (rem == 35 &&
		    yasvara_get_unaligned_le64(rest) ==
			    YASVARA_LE64('e', 't', 'c', '/', 'i', 'n', 'i', 't') &&
		    memcmp(rest + 8, "/init.yasvara-system_ext.rc", 27) == 0)
			return YASVARA_HIDE_PATH_POLICY;
		return YASVARA_HIDE_PATH_NONE;
	case 'b':
		if (yasvara_get_unaligned_le32(rest) != YASVARA_LE32('b', 'i', 'n', '/'))
			return YASVARA_HIDE_PATH_NONE;
		if (rem == 12 &&
		    yasvara_get_unaligned_le64(rest + 4) ==
			    YASVARA_LE64('a', 'd', 'b', '_', 'r', 'o', 'o', 't'))
			return YASVARA_HIDE_PATH_POLICY;
		if (rem == 20 &&
		    yasvara_get_unaligned_le64(rest + 4) ==
			    YASVARA_LE64('y', 'a', 's', 'v', 'a', 'r', 'a', '_') &&
		    yasvara_get_unaligned_le64(rest + 12) ==
			    YASVARA_LE64('s', 'u', '_', 'b', 'e', 'n', 'c', 'h'))
			return YASVARA_HIDE_PATH_POLICY;
		if (rem == 28 &&
		    yasvara_get_unaligned_le64(rest + 4) ==
			    YASVARA_LE64('y', 'a', 's', 'v', 'a', 'r', 'a', '_') &&
		    memcmp(rest + 12, "zygisk_companion", 16) == 0)
			return YASVARA_HIDE_PATH_POLICY;
		return YASVARA_HIDE_PATH_NONE;
	case 'l':
		if (rem == 26 &&
		    yasvara_get_unaligned_le64(rest) ==
			    YASVARA_LE64('l', 'i', 'b', '6', '4', '/', 'l', 'i') &&
		    memcmp(rest + 8, "byasvara_zygisk.so", 18) == 0)
			return YASVARA_HIDE_PATH_POLICY;
		if (rem == 24 &&
		    yasvara_get_unaligned_le64(rest) ==
			    YASVARA_LE64('l', 'i', 'b', '6', '4', '/', 'l', 'i') &&
		    memcmp(rest + 8, "byasvara_kait.so", 16) == 0)
			return YASVARA_HIDE_PATH_KAIT_IDLE;
		return YASVARA_HIDE_PATH_NONE;
	default:
		return YASVARA_HIDE_PATH_NONE;
	}
}

static inline u8 yasvara_match_hidden_path(const char *path)
{
	const char *rest;
	size_t len, rem;
	u64 p8;

	if (!path || path[0] != '/')
		return YASVARA_HIDE_PATH_NONE;
	len = strlen(path);
	if (len < 9)
		return YASVARA_HIDE_PATH_NONE;

	p8 = yasvara_get_unaligned_le64(path);
	if (len == 9 && p8 == YASVARA_LE64('/', 'a', 'd', 'b', '_', 'k', 'e', 'y') &&
	    path[8] == 's')
		return YASVARA_HIDE_PATH_ADB;
	if (path[1] == 'd') {
		if (p8 == YASVARA_LE64('/', 'd', 'a', 't', 'a', '/', 'a', 'd') &&
		    path[8] == 'b' && (path[9] == '\0' || path[9] == '/'))
			return YASVARA_HIDE_PATH_ADB;
		if (len >= 32 &&
		    p8 == YASVARA_LE64('/', 'd', 'a', 't', 'a', '/', 'm', 'i') &&
		    yasvara_get_unaligned_le64(path + 8) ==
			    YASVARA_LE64('s', 'c', '/', 'u', 's', 'e', 'r', '/')) {
			size_t i = 16;

			while (i < len && path[i] >= '0' && path[i] <= '9')
				i++;
			if (i > 16 && i + 15 < len && path[i] == '/' &&
			    yasvara_get_unaligned_le64(path + i + 1) ==
				    YASVARA_LE64('c', 'a', 'c', 'e', 'r', 't', 's', '-') &&
			    yasvara_get_unaligned_le32(path + i + 9) ==
				    YASVARA_LE32('a', 'd', 'd', 'e') &&
			    path[i + 13] == 'd' && path[i + 14] == '/' &&
			    path[i + 15] != '\0')
				return YASVARA_HIDE_PATH_USER_CACERT;
		}
		if (len >= 16 &&
		    p8 == YASVARA_LE64('/', 'd', 'e', 'v', '/', 's', 'o', 'c') &&
		    yasvara_get_unaligned_le32(path + 8) == YASVARA_LE32('k', 'e', 't', '/') &&
		    yasvara_is_adbd_name(path + 12))
			return YASVARA_HIDE_PATH_ADB;
		return YASVARA_HIDE_PATH_NONE;
	}
	if (len < 12)
		return YASVARA_HIDE_PATH_NONE;

	switch (path[1]) {
	case 's':
		if ((u32)p8 != YASVARA_LE32('/', 's', 'y', 's'))
			return YASVARA_HIDE_PATH_NONE;
		if (path[4] == '/') {
			if (len >= 22 &&
			    yasvara_get_unaligned_le64(path + 5) ==
				    YASVARA_LE64('f', 's', '/', 's', 'e', 'l', 'i', 'n') &&
			    yasvara_get_unaligned_le64(path + 13) ==
				    YASVARA_LE64('u', 'x', '/', 'p', 'o', 'l', 'i', 'c') &&
			    path[21] == 'y') {
				if (path[22] == '\0' || path[22] == '.' || path[22] == '-')
					return YASVARA_HIDE_PATH_POLICY;
				return YASVARA_HIDE_PATH_NONE;
			}
			if (len >= 24 &&
			    yasvara_get_unaligned_le64(path + 5) ==
				    YASVARA_LE64('k', 'e', 'r', 'n', 'e', 'l', '/', 'y') &&
			    memcmp(path + 13, "asvara_hide", 11) == 0 &&
			    (path[24] == '\0' || path[24] == '/'))
				return YASVARA_HIDE_PATH_POLICY;
			return YASVARA_HIDE_PATH_NONE;
		}
		if (p8 == YASVARA_LE64('/', 's', 'y', 's', 't', 'e', 'm', '_')) {
			if (yasvara_get_unaligned_le32(path + 8) != YASVARA_LE32('e', 'x', 't', '/'))
				return YASVARA_HIDE_PATH_NONE;
			return yasvara_match_system_ext_rest(path + 12, len - 12);
		}
		if (p8 != YASVARA_LE64('/', 's', 'y', 's', 't', 'e', 'm', '/'))
			return YASVARA_HIDE_PATH_NONE;
		rest = path + 8;
		rem = len - 8;
		switch (rest[0]) {
		case 'a':
			if (rem >= 7 &&
			    yasvara_get_unaligned_le32(rest) == YASVARA_LE32('a', 'd', 'd', 'o') &&
			    rest[4] == 'n' && rest[5] == '.' && rest[6] == 'd' &&
			    (rest[7] == '\0' || rest[7] == '/'))
				return YASVARA_HIDE_PATH_POLICY;
			return YASVARA_HIDE_PATH_NONE;
		case 'f':
			if (rem < 14 ||
			    yasvara_get_unaligned_le64(rest) !=
				    YASVARA_LE64('f', 'r', 'a', 'm', 'e', 'w', 'o', 'r') ||
			    rest[8] != 'k' || rest[9] != '/')
				return YASVARA_HIDE_PATH_NONE;
			rest += 10;
			rem -= 10;
			if (rem >= 22 &&
			    yasvara_get_unaligned_le64(rest) ==
				    YASVARA_LE64('o', 'r', 'g', '.', 'l', 'i', 'n', 'e') &&
			    memcmp(rest + 8, "ageos.platform", 14) == 0)
				return YASVARA_HIDE_PATH_POLICY;
			if (rem > 4 &&
			    yasvara_get_unaligned_le32(rest) == YASVARA_LE32('o', 'a', 't', '/') &&
			    strstr(rest + 4, "org.lineageos.platform") != NULL)
				return YASVARA_HIDE_PATH_POLICY;
			return YASVARA_HIDE_PATH_NONE;
		case 'e':
			if (rem >= 30 &&
			    yasvara_get_unaligned_le64(rest) ==
				    YASVARA_LE64('e', 't', 'c', '/', 'p', 'e', 'r', 'm') &&
			    yasvara_get_unaligned_le64(rest + 8) ==
				    YASVARA_LE64('i', 's', 's', 'i', 'o', 'n', 's', '/') &&
			    memcmp(rest + 16, "org.lineageos.", 14) == 0)
				return YASVARA_HIDE_PATH_POLICY;
			if (rem > 9 &&
			    yasvara_get_unaligned_le64(rest) ==
				    YASVARA_LE64('e', 't', 'c', '/', 'i', 'n', 'i', 't') &&
			    rest[8] == '/' &&
			    yasvara_is_system_debug_init_name_n(rest + 9, rem - 9))
				return YASVARA_HIDE_PATH_POLICY;
			return YASVARA_HIDE_PATH_NONE;
		case 'p':
			if (rem < 21 ||
			    yasvara_get_unaligned_le64(rest) !=
				    YASVARA_LE64('p', 'r', 'o', 'd', 'u', 'c', 't', '/'))
				return YASVARA_HIDE_PATH_NONE;
			rest += 8;
			rem -= 8;
			if ((rem >= 32 &&
			     yasvara_get_unaligned_le64(rest) ==
				     YASVARA_LE64('f', 'r', 'a', 'm', 'e', 'w', 'o', 'r') &&
			     memcmp(rest + 8, "k/org.lineageos.platform", 24) == 0) ||
			    (rem >= 15 &&
			     yasvara_get_unaligned_le64(rest) ==
				     YASVARA_LE64('o', 'v', 'e', 'r', 'l', 'a', 'y', '/') &&
			     yasvara_get_unaligned_le32(rest + 8) ==
				     YASVARA_LE32('L', 'i', 'n', 'e') &&
			     rest[12] == 'a' && rest[13] == 'g' && rest[14] == 'e') ||
			    (rem > 12 &&
			     yasvara_get_unaligned_le64(rest) ==
				     YASVARA_LE64('e', 't', 'c', '/', 's', 'e', 'l', 'i') &&
			     yasvara_get_unaligned_le32(rest + 8) ==
				     YASVARA_LE32('n', 'u', 'x', '/')))
				return YASVARA_HIDE_PATH_POLICY;
			if (rem == 21 &&
			    yasvara_get_unaligned_le64(rest) ==
				    YASVARA_LE64('e', 't', 'c', '/', 's', 'e', 'c', 'u') &&
			    memcmp(rest + 8, "rity/adb_keys", 13) == 0)
				return YASVARA_HIDE_PATH_ADB;
			return YASVARA_HIDE_PATH_NONE;
		case 's':
			if (rem < 23 ||
			    yasvara_get_unaligned_le64(rest) !=
				    YASVARA_LE64('s', 'y', 's', 't', 'e', 'm', '_', 'e') ||
			    rest[8] != 'x' || rest[9] != 't' || rest[10] != '/')
				return YASVARA_HIDE_PATH_NONE;
			return yasvara_match_system_ext_rest(rest + 11, rem - 11);
		case 'v':
			if (rem > 19 &&
			    yasvara_get_unaligned_le64(rest) ==
				    YASVARA_LE64('v', 'e', 'n', 'd', 'o', 'r', '/', 'e') &&
			    memcmp(rest + 8, "tc/selinux/", 11) == 0)
				return YASVARA_HIDE_PATH_POLICY;
			return YASVARA_HIDE_PATH_NONE;
		case 'x':
			if (rem == 4 &&
			    yasvara_get_unaligned_le32(rest) == YASVARA_LE32('x', 'b', 'i', 'n'))
				return YASVARA_HIDE_PATH_XBIN;
			return YASVARA_HIDE_PATH_NONE;
		default:
			return YASVARA_HIDE_PATH_NONE;
		}
	case 'v':
		if (p8 != YASVARA_LE64('/', 'v', 'e', 'n', 'd', 'o', 'r', '/'))
			return YASVARA_HIDE_PATH_NONE;
		if (len > 20 &&
		    yasvara_get_unaligned_le64(path + 8) ==
			    YASVARA_LE64('e', 't', 'c', '/', 's', 'e', 'l', 'i') &&
		    yasvara_get_unaligned_le32(path + 16) == YASVARA_LE32('n', 'u', 'x', '/'))
			return YASVARA_HIDE_PATH_POLICY;
		if (len > 24 &&
		    yasvara_get_unaligned_le64(path + 8) ==
			    YASVARA_LE64('o', 'd', 'm', '/', 'e', 't', 'c', '/') &&
		    yasvara_get_unaligned_le64(path + 16) ==
			    YASVARA_LE64('s', 'e', 'l', 'i', 'n', 'u', 'x', '/'))
			return YASVARA_HIDE_PATH_POLICY;
		if (len > 31 &&
		    memcmp(path + 8, "odm/etc/vintf/manifest/", 23) == 0 &&
		    yasvara_is_strongbox_vintf_name_n(path + 31, len - 31))
			return YASVARA_HIDE_PATH_STRONGBOX_VINTF;
		return YASVARA_HIDE_PATH_NONE;
	case 'o':
		if (len > 17 &&
		    p8 == YASVARA_LE64('/', 'o', 'd', 'm', '/', 'e', 't', 'c') &&
		    yasvara_get_unaligned_le64(path + 8) ==
			    YASVARA_LE64('/', 's', 'e', 'l', 'i', 'n', 'u', 'x') &&
		    path[16] == '/')
			return YASVARA_HIDE_PATH_POLICY;
		if (len > 24 &&
		    p8 == YASVARA_LE64('/', 'o', 'd', 'm', '/', 'e', 't', 'c') &&
		    memcmp(path + 8, "/vintf/manifest/", 16) == 0 &&
		    yasvara_is_strongbox_vintf_name_n(path + 24, len - 24))
			return YASVARA_HIDE_PATH_STRONGBOX_VINTF;
		return YASVARA_HIDE_PATH_NONE;
	case 'p':
		if (len < 22 ||
		    p8 != YASVARA_LE64('/', 'p', 'r', 'o', 'd', 'u', 'c', 't') ||
		    path[8] != '/')
			return YASVARA_HIDE_PATH_NONE;
		rest = path + 9;
		rem = len - 9;
		if ((rem >= 15 &&
		     yasvara_get_unaligned_le64(rest) ==
			     YASVARA_LE64('o', 'v', 'e', 'r', 'l', 'a', 'y', '/') &&
		     yasvara_get_unaligned_le32(rest + 8) ==
			     YASVARA_LE32('L', 'i', 'n', 'e') &&
		     rest[12] == 'a' && rest[13] == 'g' && rest[14] == 'e') ||
		    (rem >= 32 &&
		     yasvara_get_unaligned_le64(rest) ==
			     YASVARA_LE64('f', 'r', 'a', 'm', 'e', 'w', 'o', 'r') &&
		     memcmp(rest + 8, "k/org.lineageos.platform", 24) == 0) ||
		    (rem > 12 &&
		     yasvara_get_unaligned_le64(rest) ==
			     YASVARA_LE64('e', 't', 'c', '/', 's', 'e', 'l', 'i') &&
		     yasvara_get_unaligned_le32(rest + 8) ==
			     YASVARA_LE32('n', 'u', 'x', '/')))
			return YASVARA_HIDE_PATH_POLICY;
		if (rem == 21 &&
		    yasvara_get_unaligned_le64(rest) ==
			    YASVARA_LE64('e', 't', 'c', '/', 's', 'e', 'c', 'u') &&
		    memcmp(rest + 8, "rity/adb_keys", 13) == 0)
			return YASVARA_HIDE_PATH_ADB;
		return YASVARA_HIDE_PATH_NONE;
	default:
		return YASVARA_HIDE_PATH_NONE;
	}
}

static inline bool yasvara_path_eq_n(const char *path, size_t len, const char *lit, size_t lit_len)
{
	return len == lit_len && memcmp(path, lit, len) == 0;
}

#define YASVARA_DIR_EQ(p, n, lit) yasvara_path_eq_n((p), (n), (lit), sizeof(lit) - 1)

static inline u8 yasvara_classify_hide_dir_path(const char *path)
{
	size_t len;

	if (!path || path[0] != '/')
		return YASVARA_DIR_NONE;
	len = strlen(path);
	while (len > 1 && path[len - 1] == '/')
		len--;

	if (len == 1 && path[0] == '/')
		return YASVARA_DIR_ROOT;
	if (YASVARA_DIR_EQ(path, len, "/dev/socket"))
		return YASVARA_DIR_DEV_SOCKET;
	if (YASVARA_DIR_EQ(path, len, "/dev/__properties__"))
		return YASVARA_DIR_DEV_PROPERTIES;
	if (YASVARA_DIR_EQ(path, len, "/system"))
		return YASVARA_DIR_SYSTEM_ROOT;
	if (YASVARA_DIR_EQ(path, len, "/system/framework") ||
	    YASVARA_DIR_EQ(path, len, "/system_ext/framework") ||
	    YASVARA_DIR_EQ(path, len, "/system/system_ext/framework") ||
	    YASVARA_DIR_EQ(path, len, "/product/framework") ||
	    YASVARA_DIR_EQ(path, len, "/system/product/framework"))
		return YASVARA_DIR_FRAMEWORK;
	if (YASVARA_DIR_EQ(path, len, "/system/etc/permissions"))
		return YASVARA_DIR_PERMISSIONS;
	if (YASVARA_DIR_EQ(path, len, "/product/overlay") ||
	    YASVARA_DIR_EQ(path, len, "/system/product/overlay") ||
	    YASVARA_DIR_EQ(path, len, "/system_ext/overlay") ||
	    YASVARA_DIR_EQ(path, len, "/system/system_ext/overlay"))
		return YASVARA_DIR_OVERLAY;
	if (YASVARA_DIR_EQ(path, len, "/vendor/etc/selinux") ||
	    YASVARA_DIR_EQ(path, len, "/system/vendor/etc/selinux") ||
	    YASVARA_DIR_EQ(path, len, "/odm/etc/selinux") ||
	    YASVARA_DIR_EQ(path, len, "/vendor/odm/etc/selinux") ||
	    YASVARA_DIR_EQ(path, len, "/system_ext/etc/selinux") ||
	    YASVARA_DIR_EQ(path, len, "/system/system_ext/etc/selinux") ||
	    YASVARA_DIR_EQ(path, len, "/product/etc/selinux") ||
	    YASVARA_DIR_EQ(path, len, "/system/product/etc/selinux"))
		return YASVARA_DIR_SELINUX_ETC;
	if (YASVARA_DIR_EQ(path, len, "/sys/fs/selinux"))
		return YASVARA_DIR_SELINUX_FS;
	if (YASVARA_DIR_EQ(path, len, "/sys/kernel"))
		return YASVARA_DIR_SYS_KERNEL;
	if (YASVARA_DIR_EQ(path, len, "/system_ext/bin") ||
	    YASVARA_DIR_EQ(path, len, "/system/system_ext/bin"))
		return YASVARA_DIR_SYSTEM_EXT_BIN;
	if (YASVARA_DIR_EQ(path, len, "/system_ext/lib64") ||
	    YASVARA_DIR_EQ(path, len, "/system/system_ext/lib64"))
		return YASVARA_DIR_SYSTEM_EXT_LIB64;
	if (YASVARA_DIR_EQ(path, len, "/system/etc/init"))
		return YASVARA_DIR_SYSTEM_INIT;
	if (YASVARA_DIR_EQ(path, len, "/system_ext/etc/init") ||
	    YASVARA_DIR_EQ(path, len, "/system/system_ext/etc/init"))
		return YASVARA_DIR_SYSTEM_EXT_INIT;
	if (YASVARA_DIR_EQ(path, len, "/product/etc/security") ||
	    YASVARA_DIR_EQ(path, len, "/system/product/etc/security"))
		return YASVARA_DIR_PRODUCT_SECURITY;
	if (YASVARA_DIR_EQ(path, len, "/odm/etc/vintf/manifest") ||
	    YASVARA_DIR_EQ(path, len, "/vendor/odm/etc/vintf/manifest"))
		return YASVARA_DIR_ODM_VINTF_MANIFEST;
	if (len >= 31 &&
	    yasvara_get_unaligned_le64(path) ==
		    YASVARA_LE64('/', 'd', 'a', 't', 'a', '/', 'm', 'i') &&
	    yasvara_get_unaligned_le64(path + 8) ==
		    YASVARA_LE64('s', 'c', '/', 'u', 's', 'e', 'r', '/')) {
		size_t i = 16;

		while (i < len && path[i] >= '0' && path[i] <= '9')
			i++;
		if (i > 16 && i + 14 == len && path[i] == '/' &&
		    yasvara_get_unaligned_le64(path + i + 1) ==
			    YASVARA_LE64('c', 'a', 'c', 'e', 'r', 't', 's', '-') &&
		    yasvara_get_unaligned_le32(path + i + 9) ==
			    YASVARA_LE32('a', 'd', 'd', 'e') &&
		    path[i + 13] == 'd')
			return YASVARA_DIR_USER_CACERTS;
	}
	return YASVARA_DIR_NONE;
}

#undef YASVARA_DIR_EQ
#undef YASVARA_STARTS

static inline bool yasvara_should_hide_dirent_n(u8 kind, const char *name, int namlen)
{
	if (!name || namlen <= 0)
		return false;
	if (name[0] == '.' && (namlen == 1 || (namlen == 2 && name[1] == '.')))
		return false;

	switch (kind) {
	case YASVARA_DIR_DEV_SOCKET:
		return (namlen == 4 && memcmp(name, "adbd", 4) == 0) ||
		       (namlen == 11 && memcmp(name, "adbd.secure", 11) == 0);
	case YASVARA_DIR_SYSTEM_ROOT:
		return (namlen == 7 && memcmp(name, "addon.d", 7) == 0) ||
		       (namlen == 4 &&
			yasvara_get_unaligned_le32(name) == YASVARA_LE32('x', 'b', 'i', 'n'));
	case YASVARA_DIR_FRAMEWORK:
		return (namlen >= 22 && memcmp(name, "org.lineageos.platform", 22) == 0) ||
		       (namlen >= 13 && memcmp(name, "yasvara-kait.", 13) == 0);
	case YASVARA_DIR_PERMISSIONS:
		return namlen >= 14 && memcmp(name, "org.lineageos.", 14) == 0;
	case YASVARA_DIR_OVERLAY:
		return namlen >= 7 && memcmp(name, "Lineage", 7) == 0;
	case YASVARA_DIR_SELINUX_ETC:
		return true;
	case YASVARA_DIR_SELINUX_FS:
		return yasvara_is_selinux_policy_name_n(name, (size_t)namlen);
	case YASVARA_DIR_SYS_KERNEL:
		return namlen == 12 && memcmp(name, "yasvara_hide", 12) == 0;
	case YASVARA_DIR_SYSTEM_EXT_BIN:
		return (namlen == 8 && memcmp(name, "adb_root", 8) == 0) ||
		       (namlen == 24 && memcmp(name, "yasvara_zygisk_companion", 24) == 0) ||
		       (namlen == 16 && memcmp(name, "yasvara_su_bench", 16) == 0);
	case YASVARA_DIR_SYSTEM_EXT_LIB64:
		return namlen >= 11 && memcmp(name, "libyasvara_", 11) == 0;
	case YASVARA_DIR_SYSTEM_INIT:
		return yasvara_is_system_debug_init_name_n(name, (size_t)namlen);
	case YASVARA_DIR_SYSTEM_EXT_INIT:
		return namlen >= 13 && memcmp(name, "init.yasvara-", 13) == 0;
	case YASVARA_DIR_DEV_PROPERTIES:
		return yasvara_is_hidden_prop_ctx_name_n(name, (size_t)namlen);
	case YASVARA_DIR_ROOT:
	case YASVARA_DIR_PRODUCT_SECURITY:
		return namlen == 8 &&
		       yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('a', 'd', 'b', '_', 'k', 'e', 'y', 's');
	case YASVARA_DIR_USER_CACERTS:
		return true;
	case YASVARA_DIR_ODM_VINTF_MANIFEST:
		return yasvara_is_strongbox_vintf_name_n(name, (size_t)namlen);
	default:
		return false;
	}
}

static inline bool yasvara_is_jdwp_control_bytes(unsigned short family,
						 const char *sun_path,
						 int addr_len,
						 size_t path_offset)
{
	if (family != 1 /* AF_UNIX */ || !sun_path)
		return false;
	if (addr_len != (int)(path_offset + 1 + 12))
		return false;
	return sun_path[0] == '\0' && memcmp(sun_path + 1, "jdwp-control", 12) == 0;
}

/*
 * Zero-overhead /proc/net/unix socket-path filter for app UIDs.
 * Hides abstract @jdwp-control and filesystem sockets under /dev/socket/adbd*,
 * /data/misc/yasvara_root/, and /data/adb/ without allocations or locks.
 */
static inline bool yasvara_should_hide_unix_proc_path_n(const char *sun_path, int len)
{
	u64 p8;

	if (!sun_path || len < 9)
		return false;

	/* Abstract namespace socket: leading '\0', no trailing NUL. */
	if (sun_path[0] == '\0') {
		return len == 13 &&
		       yasvara_get_unaligned_le64(sun_path + 1) ==
			       YASVARA_LE64('j', 'd', 'w', 'p', '-', 'c', 'o', 'n') &&
		       yasvara_get_unaligned_le32(sun_path + 9) ==
			       YASVARA_LE32('t', 'r', 'o', 'l');
	}

	if (sun_path[0] != '/' || sun_path[1] != 'd')
		return false;

	/* Filesystem AF_UNIX addr->len includes trailing NUL; strip if present. */
	if (sun_path[len - 1] == '\0')
		len--;
	if (len < 9)
		return false;

	p8 = yasvara_get_unaligned_le64(sun_path);
	if (p8 == YASVARA_LE64('/', 'd', 'e', 'v', '/', 's', 'o', 'c')) {
		if ((len == 16 || len == 23) &&
		    yasvara_get_unaligned_le64(sun_path + 8) ==
			    YASVARA_LE64('k', 'e', 't', '/', 'a', 'd', 'b', 'd')) {
			return len == 16 ||
			       memcmp(sun_path + 16, ".secure", 7) == 0;
		}
		return false;
	}
	if (p8 == YASVARA_LE64('/', 'd', 'a', 't', 'a', '/', 'm', 'i')) {
		return len >= 23 &&
		       yasvara_get_unaligned_le64(sun_path + 8) ==
			       YASVARA_LE64('s', 'c', '/', 'y', 'a', 's', 'v', 'a') &&
		       yasvara_get_unaligned_le32(sun_path + 16) ==
			       YASVARA_LE32('r', 'a', '_', 'r') &&
		       sun_path[20] == 'o' && sun_path[21] == 'o' &&
		       sun_path[22] == 't' &&
		       (len == 23 || sun_path[23] == '/');
	}
	if (p8 == YASVARA_LE64('/', 'd', 'a', 't', 'a', '/', 'a', 'd')) {
		return sun_path[8] == 'b' && (len == 9 || sun_path[9] == '/');
	}
	return false;
}

/*
 * False-negative-free 64-bit Bloom bitmasks over name length and first/second
 * bytes (dentry->d_name.hash is salted by parent dentry pointer via
 * full_name_hash() so it cannot be used as a name-only Bloom key).
 */
#define YASVARA_PARENT_LEN_MASK		((1ULL << 3) | (1ULL << 7) | (1ULL << 8) | (1ULL << 12) | (1ULL << 13))
#define YASVARA_PARENT_FIRST_MASK \
	((1ULL << ('a' - 'a')) | (1ULL << ('c' - 'a')) | \
	 (1ULL << ('m' - 'a')) | (1ULL << ('s' - 'a')) | \
	 (1ULL << ('y' - 'a')))

#define YASVARA_LEAF_LEN_MASK		((1ULL << 3) | (1ULL << 4) | (~0ULL << 6))
#define YASVARA_LEAF_FIRST_MASK \
	((1ULL << ('L' - 'L')) | (1ULL << ('a' - 'L')) | \
	 (1ULL << ('b' - 'L')) | (1ULL << ('i' - 'L')) | \
	 (1ULL << ('l' - 'L')) | (1ULL << ('o' - 'L')) | \
	 (1ULL << ('p' - 'L')) | (1ULL << ('x' - 'L')) | \
	 (1ULL << ('y' - 'L')))
#define YASVARA_LEAF_SECOND_MASK \
	((1ULL << ('a' - 'a')) | (1ULL << ('b' - 'a')) | \
	 (1ULL << ('d' - 'a')) | (1ULL << ('i' - 'a')) | \
	 (1ULL << ('n' - 'a')) | (1ULL << ('o' - 'a')) | \
	 (1ULL << ('r' - 'a')) | (1ULL << ('t' - 'a')))

#define YASVARA_DIR_LEN_MASK \
	((1ULL << 3) | (1ULL << 4) | (1ULL << 5) | (1ULL << 6) | \
	 (1ULL << 7) | (1ULL << 8) | (1ULL << 9) | (1ULL << 11) | \
	 (1ULL << 13) | (1ULL << 14))
#define YASVARA_DIR_FIRST_MASK \
	((1ULL << ('_' - '_')) | (1ULL << ('b' - '_')) | \
	 (1ULL << ('c' - '_')) | (1ULL << ('f' - '_')) | \
	 (1ULL << ('i' - '_')) | (1ULL << ('k' - '_')) | \
	 (1ULL << ('l' - '_')) | (1ULL << ('m' - '_')) | \
	 (1ULL << ('o' - '_')) | (1ULL << ('p' - '_')) | \
	 (1ULL << ('s' - '_')))

static inline bool yasvara_parent_name_maybe_hidden_n(const char *name, size_t len)
{
	unsigned int c0;

	if (!name || len > 13 || !(YASVARA_PARENT_LEN_MASK & (1ULL << len)))
		return false;
	c0 = (unsigned int)((unsigned char)name[0] - (unsigned char)'a');
	if (c0 >= 64 || !(YASVARA_PARENT_FIRST_MASK & (1ULL << c0)))
		return false;
	if (len == 3)
		return name[0] == 'a' && name[1] == 'd' && name[2] == 'b';
	if (len == 7) {
		u32 p4 = yasvara_get_unaligned_le32(name);

		if (p4 == YASVARA_LE32('s', 'e', 'l', 'i'))
			return name[4] == 'n' && name[5] == 'u' && name[6] == 'x';
		if (p4 == YASVARA_LE32('a', 'd', 'd', 'o'))
			return name[4] == 'n' && name[5] == '.' && name[6] == 'd';
		return false;
	}
	if (len == 8)
		return yasvara_get_unaligned_le64(name) ==
		       YASVARA_LE64('m', 'a', 'n', 'i', 'f', 'e', 's', 't');
	if (len == 13)
		return yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('c', 'a', 'c', 'e', 'r', 't', 's', '-') &&
		       yasvara_get_unaligned_le32(name + 8) ==
			       YASVARA_LE32('a', 'd', 'd', 'e') &&
		       name[12] == 'd';
	return yasvara_get_unaligned_le64(name) ==
		       YASVARA_LE64('y', 'a', 's', 'v', 'a', 'r', 'a', '_') &&
	       yasvara_get_unaligned_le32(name + 8) == YASVARA_LE32('h', 'i', 'd', 'e');
}

static inline bool yasvara_leaf_name_maybe_hidden_n(const char *name, size_t len)
{
	unsigned int c0, c1;

	if (!name || (len < 64 && !(YASVARA_LEAF_LEN_MASK & (1ULL << len))))
		return false;
	c0 = (unsigned int)((unsigned char)name[0] - (unsigned char)'L');
	if (c0 >= 64 || !(YASVARA_LEAF_FIRST_MASK & (1ULL << c0)))
		return false;
	c1 = (unsigned int)((unsigned char)name[1] - (unsigned char)'a');
	if (c1 >= 64 || !(YASVARA_LEAF_SECOND_MASK & (1ULL << c1)))
		return false;

	switch (name[0]) {
	case 'a': {
		u32 p4;

		if (len == 3)
			return name[1] == 'd' && name[2] == 'b';
		p4 = yasvara_get_unaligned_le32(name);

		if ((len == 4 || len == 11) && p4 == YASVARA_LE32('a', 'd', 'b', 'd'))
			return true;
		if (len == 7 && p4 == YASVARA_LE32('a', 'd', 'd', 'o') &&
		    name[4] == 'n' && name[5] == '.' && name[6] == 'd')
			return true;
		if (len == 19 && memcmp(name, "atrace_userdebug.rc", 19) == 0)
			return true;
		if (len != 8)
			return false;
		{
			u64 p8 = yasvara_get_unaligned_le64(name);

			return p8 == YASVARA_LE64('a', 'd', 'b', '_', 'r', 'o', 'o', 't') ||
			       p8 == YASVARA_LE64('a', 'd', 'b', '_', 'k', 'e', 'y', 's');
		}
	}
	case 'b':
		return len == 17 && memcmp(name, "bootstat-debug.rc", 17) == 0;
	case 'i':
		if (len == 13 && memcmp(name, "init-debug.rc", 13) == 0)
			return true;
		return len >= 13 &&
		       yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('i', 'n', 'i', 't', '.', 'y', 'a', 's') &&
		       yasvara_get_unaligned_le32(name + 8) ==
			       YASVARA_LE32('v', 'a', 'r', 'a') &&
		       name[12] == '-';
	case 'l':
		return len >= 11 &&
		       yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('l', 'i', 'b', 'y', 'a', 's', 'v', 'a') &&
		       name[8] == 'r' && name[9] == 'a' && name[10] == '_';
	case 'p':
		return len >= 6 && yasvara_is_selinux_policy_name_n(name, len);
	case 'o':
		return len >= 14 &&
		       yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('o', 'r', 'g', '.', 'l', 'i', 'n', 'e') &&
		       yasvara_get_unaligned_le32(name + 8) ==
			       YASVARA_LE32('a', 'g', 'e', 'o') &&
		       name[12] == 's' && name[13] == '.';
	case 'L':
		return len >= 7 &&
		       yasvara_get_unaligned_le32(name) == YASVARA_LE32('L', 'i', 'n', 'e') &&
		       name[4] == 'a' && name[5] == 'g' && name[6] == 'e';
	case 'x':
		return len == 4 &&
		       yasvara_get_unaligned_le32(name) == YASVARA_LE32('x', 'b', 'i', 'n');
	case 'y': {
		u64 p8;

		if (len < 12)
			return false;
		p8 = yasvara_get_unaligned_le64(name);
		if (p8 == YASVARA_LE64('y', 'a', 's', 'v', 'a', 'r', 'a', '-'))
			return len >= 13 &&
			       yasvara_get_unaligned_le32(name + 8) ==
				       YASVARA_LE32('k', 'a', 'i', 't') &&
			       name[12] == '.';
		if (p8 != YASVARA_LE64('y', 'a', 's', 'v', 'a', 'r', 'a', '_'))
			return false;
		switch (len) {
		case 12:
			return yasvara_get_unaligned_le32(name + 8) ==
			       YASVARA_LE32('h', 'i', 'd', 'e');
		case 16:
			return yasvara_get_unaligned_le64(name + 8) ==
			       YASVARA_LE64('s', 'u', '_', 'b', 'e', 'n', 'c', 'h');
		case 24:
			return yasvara_get_unaligned_le64(name + 8) ==
				       YASVARA_LE64('z', 'y', 'g', 'i', 's', 'k', '_', 'c') &&
			       yasvara_get_unaligned_le64(name + 16) ==
				       YASVARA_LE64('o', 'm', 'p', 'a', 'n', 'i', 'o', 'n');
		default:
			return false;
		}
	}
	default:
		return false;
	}
}

static inline bool yasvara_dir_name_maybe_hidden_n(const char *name, size_t len)
{
	unsigned int c0;

	if (!name || len > 14 || !(YASVARA_DIR_LEN_MASK & (1ULL << len)))
		return false;
	c0 = (unsigned int)((unsigned char)name[0] - (unsigned char)'_');
	if (c0 >= 64 || !(YASVARA_DIR_FIRST_MASK & (1ULL << c0)))
		return false;

	switch (len) {
	case 3:
		return name[0] == 'b' && name[1] == 'i' && name[2] == 'n';
	case 4:
		return yasvara_get_unaligned_le32(name) == YASVARA_LE32('i', 'n', 'i', 't');
	case 5:
		return yasvara_get_unaligned_le32(name) == YASVARA_LE32('l', 'i', 'b', '6') &&
		       name[4] == '4';
	case 6: {
		u32 p4 = yasvara_get_unaligned_le32(name);

		return (p4 == YASVARA_LE32('s', 'o', 'c', 'k') && name[4] == 'e' && name[5] == 't') ||
		       (p4 == YASVARA_LE32('s', 'y', 's', 't') && name[4] == 'e' && name[5] == 'm') ||
		       (p4 == YASVARA_LE32('k', 'e', 'r', 'n') && name[4] == 'e' && name[5] == 'l');
	}
	case 7: {
		u32 p4 = yasvara_get_unaligned_le32(name);

		return (p4 == YASVARA_LE32('o', 'v', 'e', 'r') &&
			name[4] == 'l' && name[5] == 'a' && name[6] == 'y') ||
		       (p4 == YASVARA_LE32('s', 'e', 'l', 'i') &&
			name[4] == 'n' && name[5] == 'u' && name[6] == 'x');
	}
	case 8: {
		u64 p8 = yasvara_get_unaligned_le64(name);

		return p8 == YASVARA_LE64('s', 'e', 'c', 'u', 'r', 'i', 't', 'y') ||
		       p8 == YASVARA_LE64('m', 'a', 'n', 'i', 'f', 'e', 's', 't');
	}
	case 9:
		return yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('f', 'r', 'a', 'm', 'e', 'w', 'o', 'r') &&
		       name[8] == 'k';
	case 11:
		return yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('p', 'e', 'r', 'm', 'i', 's', 's', 'i') &&
		       name[8] == 'o' && name[9] == 'n' && name[10] == 's';
	case 13:
		return yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('c', 'a', 'c', 'e', 'r', 't', 's', '-') &&
		       yasvara_get_unaligned_le32(name + 8) ==
			       YASVARA_LE32('a', 'd', 'd', 'e') &&
		       name[12] == 'd';
	case 14:
		return yasvara_get_unaligned_le64(name) ==
			       YASVARA_LE64('_', '_', 'p', 'r', 'o', 'p', 'e', 'r') &&
		       yasvara_get_unaligned_le32(name + 8) ==
			       YASVARA_LE32('t', 'i', 'e', 's') &&
		       name[12] == '_' && name[13] == '_';
	default:
		return false;
	}
}

#ifdef __KERNEL__
bool yasvara_should_hide_path_slow(const struct path *path, int open_flag, bool is_open);
u8 yasvara_classify_hide_dir_slow(const struct path *path);

static inline bool yasvara_qstr_is_hidden_parent(const struct qstr *q)
{
	u32 len = READ_ONCE(q->len);

	if (len > 13 || !(YASVARA_PARENT_LEN_MASK & (1ULL << len)))
		return false;
	return yasvara_parent_name_maybe_hidden_n((const char *)READ_ONCE(q->name), len);
}

/* Sub-nanosecond RCU dentry prefilter: rejects >99.99% of paths before ever calling d_path(). */
static inline bool yasvara_dentry_maybe_hidden(const struct dentry *dentry)
{
	const struct dentry *parent, *gp;
	u32 len;
	bool hit = false;

	if (unlikely(!dentry))
		return false;
	rcu_read_lock();
	len = READ_ONCE(dentry->d_name.len);
	if (len >= 64 || (YASVARA_LEAF_LEN_MASK & (1ULL << len)))
		hit = yasvara_leaf_name_maybe_hidden_n(
			(const char *)READ_ONCE(dentry->d_name.name), len);
	if (!hit) {
		parent = READ_ONCE(dentry->d_parent);
		if (parent && parent != dentry) {
			if (yasvara_qstr_is_hidden_parent(&parent->d_name)) {
				hit = true;
			} else {
				gp = READ_ONCE(parent->d_parent);
				if (gp && gp != parent &&
				    yasvara_qstr_is_hidden_parent(&gp->d_name))
					hit = true;
			}
		}
	}
	rcu_read_unlock();
	return hit;
}

static inline bool yasvara_dentry_maybe_hide_dir(const struct dentry *dentry)
{
	u32 len;
	bool hit = false;

	if (unlikely(!dentry))
		return false;
	/* Mountpoint roots (e.g. "/" or overlayfs "/system") have d_name == "/". */
	if (unlikely(READ_ONCE(dentry->d_parent) == dentry))
		return true;
	rcu_read_lock();
	len = READ_ONCE(dentry->d_name.len);
	if (len <= 14 && (YASVARA_DIR_LEN_MASK & (1ULL << len)))
		hit = yasvara_dir_name_maybe_hidden_n(
			(const char *)READ_ONCE(dentry->d_name.name), len);
	rcu_read_unlock();
	return hit;
}

static __always_inline bool yasvara_should_hide_open(const struct path *path, int open_flag)
{
	struct dentry *dentry;

	if (likely(!yasvara_is_app_uid()))
		return false;
	dentry = READ_ONCE(path->dentry);
	if (likely(dentry && (READ_ONCE(dentry->d_flags) & DCACHE_YASVARA_PATH_SAFE)))
		return false;
	return yasvara_should_hide_path_slow(path, open_flag, true);
}

static __always_inline bool yasvara_should_hide_stat(const struct path *path)
{
	struct dentry *dentry;

	if (likely(!yasvara_is_app_uid()))
		return false;
	dentry = READ_ONCE(path->dentry);
	if (likely(dentry && (READ_ONCE(dentry->d_flags) & DCACHE_YASVARA_PATH_SAFE)))
		return false;
	return yasvara_should_hide_path_slow(path, 0, false);
}

static __always_inline u8 yasvara_classify_hide_dir(const struct path *path)
{
	if (likely(!yasvara_is_app_uid()))
		return YASVARA_DIR_NONE;
	if (likely(!yasvara_dentry_maybe_hide_dir(path->dentry)))
		return YASVARA_DIR_NONE;
	return yasvara_classify_hide_dir_slow(path);
}

static __always_inline bool yasvara_should_refuse_unix_connect(
	const struct sockaddr_un *sunaddr, int addr_len)
{
	if (likely(addr_len != (int)(offsetof(struct sockaddr_un, sun_path) + 1 + 12)))
		return false;
	if (likely(!yasvara_is_jdwp_control_bytes(sunaddr->sun_family, sunaddr->sun_path,
						  addr_len,
						  offsetof(struct sockaddr_un, sun_path))))
		return false;
	return yasvara_is_app_uid();
}
static __always_inline void yasvara_maybe_attach_shadow_prop(struct file *file)
{
	struct inode *prop_dir;

	if (likely(!yasvara_shadow_props_on()))
		return;
	prop_dir = READ_ONCE(yasvara_prop_dir_inode);
	if (likely(!prop_dir || !file->f_path.dentry ||
		   !file->f_path.dentry->d_parent ||
		   d_inode(file->f_path.dentry->d_parent) != prop_dir))
		return;
	if (unlikely((file->f_flags & O_ACCMODE) != O_RDONLY ||
		     (file->f_mode & FMODE_PATH)))
		return;
	if (!yasvara_is_app_uid())
		return;
	yasvara_attach_shadow_prop_slow(file);
}
#endif

#endif /* _LINUX_YASVARA_HIDE_H */
