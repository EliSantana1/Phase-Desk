# SPDX-License-Identifier: GPL-2.0-only
vibeshine_drm-y := \
	vkms_drv.o \
	vibeshine_drm_dumb.o \
	vkms_plane.o \
	vkms_output.o \
	vkms_formats.o \
	vkms_crtc.o \
	vkms_composer.o \
	vkms_writeback.o \
	vkms_connector.o \
	vkms_config.o \
	vkms_configfs.o \
	vkms_colorop.o \
	vkms_luts.o

obj-m += vibeshine_drm.o

# What this kernel's DRM headers offer. Tested against the headers this build uses, not
# the kernel's version number: distributions backport, and DRM moved its state hooks over
# several releases (7.3 had both forms, 7.4 dropped the plane and CRTC reset hooks).
# -w: "drm_atomic_helper_connector_reset" must not match its "__" variant.
vibeshine_drm_hdr := $(srctree)/include/drm
vibeshine_drm_has = $(shell grep -qsw $(1) $(vibeshine_drm_hdr)/$(2) && echo 1 || echo 0)
ccflags-y += -DVIBESHINE_DRM_HAS_SHADOW_PLANE_RESET=$(call vibeshine_drm_has,__drm_gem_reset_shadow_plane,drm_gem_atomic_helper.h)
ccflags-y += -DVIBESHINE_DRM_HAS_CRTC_RESET=$(call vibeshine_drm_has,__drm_atomic_helper_crtc_reset,drm_atomic_state_helper.h)
ccflags-y += -DVIBESHINE_DRM_HAS_CONNECTOR_RESET=$(call vibeshine_drm_has,drm_atomic_helper_connector_reset,drm_atomic_state_helper.h)
