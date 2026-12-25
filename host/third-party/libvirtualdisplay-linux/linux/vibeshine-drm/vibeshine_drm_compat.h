/* SPDX-License-Identifier: GPL-2.0+ */

#ifndef _VIBESHINE_DRM_COMPAT_H_
#define _VIBESHINE_DRM_COMPAT_H_

#include <linux/version.h>
#include <linux/slab.h>

/*
 * Phase Desk tracks current VKMS, while the packaged driver also supports the
 * Linux 6.16 DRM API used by SteamOS 3.8. Keep compatibility decisions here
 * so that the imported code stays readable and each kernel-era fallback has
 * one documented boundary.
 *
 * Include this only after a translation unit's Linux and DRM headers. Linux
 * 7.2 renamed the DRM atomic transaction type without changing the callback
 * contract used by VKMS.
 */
#define VIBESHINE_DRM_MIN_KERNEL_VERSION KERNEL_VERSION(6, 16, 0)

/* Keep the kernel's default PRIME import while overriding dumb allocation.
 * Linux 6.17 switched shmem imports to the no-map callback.
 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 17, 0)
#define VIBESHINE_DRM_SHMEM_PRIME_DRIVER_OPS \
	.gem_prime_import = drm_gem_shmem_prime_import_no_map
#else
#define VIBESHINE_DRM_SHMEM_PRIME_DRIVER_OPS \
	.gem_prime_import_sg_table = drm_gem_shmem_prime_import_sg_table
#endif

/* Full color-pipeline and programmable background support use the 7.1 API. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(7, 1, 0)
#define VIBESHINE_DRM_HAS_COLOR_PIPELINE 1
#define VIBESHINE_DRM_HAS_BACKGROUND_COLOR 1
#else
#define VIBESHINE_DRM_HAS_COLOR_PIPELINE 0
#define VIBESHINE_DRM_HAS_BACKGROUND_COLOR 0
#endif

/* Phase Desk's VRR-aware DRM vblank-helper path requires Linux 7.0. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(7, 0, 0)
#define VIBESHINE_DRM_HAS_VBLANK_HELPER 1
#define VIBESHINE_DRM_HAS_SHARPNESS_STRENGTH 1
#else
#define VIBESHINE_DRM_HAS_VBLANK_HELPER 0
#define VIBESHINE_DRM_HAS_SHARPNESS_STRENGTH 0
#endif

/* The typed zero-allocation helpers were added in Linux 7.0. */
#if LINUX_VERSION_CODE < KERNEL_VERSION(7, 0, 0)
#ifndef kzalloc_obj
#define kzalloc_obj(P, ...) kzalloc(sizeof(P), GFP_KERNEL)
#endif
#ifndef kzalloc_objs
#define kzalloc_objs(P, COUNT, ...) kcalloc((COUNT), sizeof(P), GFP_KERNEL)
#endif
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(7, 2, 0)
#define drm_atomic_commit drm_atomic_state
#endif

/*
 * Initial-state hooks. Linux 7.4 removed drm_plane_funcs.reset and drm_crtc_funcs.reset
 * (and their helpers) in favour of atomic_create_state; connectors still have both. The
 * Makefile tests the kernel's headers for the old helpers; these are the fallbacks for a
 * build that bypasses it.
 */
#ifndef VIBESHINE_DRM_HAS_SHADOW_PLANE_RESET
#define VIBESHINE_DRM_HAS_SHADOW_PLANE_RESET (LINUX_VERSION_CODE < KERNEL_VERSION(7, 4, 0))
#endif
#ifndef VIBESHINE_DRM_HAS_CRTC_RESET
#define VIBESHINE_DRM_HAS_CRTC_RESET (LINUX_VERSION_CODE < KERNEL_VERSION(7, 4, 0))
#endif
#ifndef VIBESHINE_DRM_HAS_CONNECTOR_RESET
#define VIBESHINE_DRM_HAS_CONNECTOR_RESET 1
#endif

/* The connector's initial-state hook, whichever form this kernel has. */
#if VIBESHINE_DRM_HAS_CONNECTOR_RESET
#define VIBESHINE_DRM_CONNECTOR_INITIAL_STATE \
	.reset = drm_atomic_helper_connector_reset
#else
#define VIBESHINE_DRM_CONNECTOR_INITIAL_STATE \
	.atomic_create_state = drm_atomic_helper_connector_create_state
#endif

#endif /* _VIBESHINE_DRM_COMPAT_H_ */
