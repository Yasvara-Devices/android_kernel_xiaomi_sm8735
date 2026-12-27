/* SPDX-License-Identifier: GPL-2.0 */
#undef TRACE_SYSTEM
#define TRACE_SYSTEM mm

#define TRACE_INCLUDE_PATH trace/hooks

#if !defined(_TRACE_HOOK_MM_H) || defined(TRACE_HEADER_MULTI_READ)
#define _TRACE_HOOK_MM_H

#include <trace/hooks/vendor_hooks.h>

struct shmem_inode_info;
struct folio;

DECLARE_RESTRICTED_HOOK(android_rvh_shmem_get_folio,
			TP_PROTO(struct shmem_inode_info *info, struct folio **folio, int order),
			TP_ARGS(info, folio, order), 3);

DECLARE_RESTRICTED_HOOK(android_rvh_bitmap_find_best_next_area,
			TP_PROTO(unsigned long *bitmap,
				 unsigned long bitmap_maxno,
				 unsigned long start,
				 unsigned int bitmap_count,
				 unsigned long mask,
				 unsigned long offset,
				 unsigned long *bitmap_no,
				 bool status),
			TP_ARGS(bitmap, bitmap_maxno, start, bitmap_count, mask,
				offset, bitmap_no, status), 1);
/*

DECLARE_RESTRICTED_HOOK(android_rvh_set_skip_swapcache_flags,
			TP_PROTO(gfp_t *flags),
			TP_ARGS(flags), 1);
DECLARE_RESTRICTED_HOOK(android_rvh_set_gfp_zone_flags,
			TP_PROTO(gfp_t *flags),
			TP_ARGS(flags), 1);
DECLARE_RESTRICTED_HOOK(android_rvh_set_readahead_gfp_mask,
			TP_PROTO(gfp_t *flags),
			TP_ARGS(flags), 1);

*/
#endif /* _TRACE_HOOK_MM_H */

/* This part must be outside protection */
#include <trace/define_trace.h>
