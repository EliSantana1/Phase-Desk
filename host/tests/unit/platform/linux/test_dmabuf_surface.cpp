/**
 * @file tests/unit/platform/linux/test_dmabuf_surface.cpp
 * @brief Capture failure and descriptor-reuse regressions using real file descriptors.
 */
#include "../../../tests_common.h"

#include <src/platform/linux/dmabuf_surface.h>

#include <cerrno>
#include <fcntl.h>
#include <memory>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <sys/eventfd.h>
#include <sys/mman.h>

namespace {
  TEST(DmabufSurface, LayoutDiagnosticIncludesSinglePlaneXrgbImportLayout) {
    egl::surface_descriptor_t surface;
    surface.width = 2190;
    surface.height = 1179;
    surface.fourcc = 0x34325258;  // DRM_FORMAT_XRGB8888 uses one image plane.
    surface.modifier = 0x0100000000000001;
    surface.fds[0] = 17;
    surface.pitches[0] = 8960;
    surface.offsets[0] = 0;

    EXPECT_EQ(egl::describe_surface_layout(surface),
              "width=2190 height=1179 fourcc=0x34325258 modifier=0x100000000000001 "
              "fd_slot_count=1 fd_slots=[0{pitch=8960,offset=0}]");
  }

  TEST(DmabufSurface, LayoutDiagnosticPreservesSlotsOfMalformedSparseDescriptor) {
    egl::surface_descriptor_t surface;
    surface.width = 2190;
    surface.height = 1179;
    surface.fourcc = 0x34325258;  // Deliberately malformed: XRGB has no second image plane.
    surface.modifier = 0x0100000000000001;
    surface.fds[0] = 17;
    surface.pitches[0] = 8960;
    surface.offsets[0] = 0;
    surface.fds[2] = 19;
    surface.pitches[2] = 4480;
    surface.offsets[2] = 10557440;

    EXPECT_EQ(egl::describe_surface_layout(surface),
              "width=2190 height=1179 fourcc=0x34325258 modifier=0x100000000000001 "
              "fd_slot_count=2 fd_slots=[0{pitch=8960,offset=0},2{pitch=4480,offset=10557440}]");
  }

  TEST(DmabufSurface, CpuFallbackRequiresKnownLayoutForManagedImports) {
    egl::surface_descriptor_t surface;
    surface.direct_import_required = true;
    surface.modifier = 0;
    EXPECT_TRUE(egl::can_cpu_upload_surface(surface));

    surface.modifier = 0x00ffffffffffffffULL;
    EXPECT_FALSE(egl::can_cpu_upload_surface(surface));
    surface.direct_import_required = false;
    EXPECT_TRUE(egl::can_cpu_upload_surface(surface));

    // The block-linear modifier observed in the NVIDIA scanout probe.
    surface.modifier = 0x0300000000606013ULL;
    EXPECT_FALSE(egl::can_cpu_upload_surface(surface));
    surface.direct_import_required = true;
    EXPECT_FALSE(egl::can_cpu_upload_surface(surface));
  }

  TEST(DmabufSurface, SuccessfulDirectImportSkipsBothFallbacks) {
    egl::surface_descriptor_t surface;
    int imports = 0;
    int copies = 0;
    int uploads = 0;
    const auto result = egl::import_source_with_fallbacks(surface,
      [&](const auto &) { ++imports; return std::optional<int> {17}; },
      [&](const auto &) { ++copies; return std::optional<int> {20}; },
      [&](const auto &) { ++uploads; return std::optional<int> {23}; });
    EXPECT_EQ(result, 17);
    EXPECT_EQ(imports, 1);
    EXPECT_EQ(copies, 0);
    EXPECT_EQ(uploads, 0);
  }

  TEST(DmabufSurface, SuccessfulGpuCopySkipsCpuUploadForAnyModifier) {
    for (const auto modifier : {0ULL, 0x00ffffffffffffffULL, 0x0300000000606013ULL}) {
      egl::surface_descriptor_t surface;
      surface.modifier = modifier;
      surface.direct_import_required = true;
      const auto result = egl::import_source_with_fallbacks(surface,
        [](const auto &) { return std::optional<int> {}; },
        [&](const auto &descriptor) {
          EXPECT_EQ(&descriptor, &surface);
          return std::optional<int> {20};
        },
        [](const auto &) {
          ADD_FAILURE() << "CPU upload after a successful GPU copy";
          return std::optional<int> {};
        });
      EXPECT_EQ(result, 20);
    }
  }

  TEST(DmabufSurface, FailedLinearImportUploadsWithoutChangingRequestedLayout) {
    for (const auto &[width, height, pitch] : {
           std::tuple {3440, 1440, 13760u},
           std::tuple {3440, 1440, 13824u},
           std::tuple {3456, 1440, 13824u},
           std::tuple {2190, 1179, 8960u}}) {
      egl::surface_descriptor_t surface;
      surface.width = width;
      surface.height = height;
      surface.pitches[0] = pitch;
      surface.offsets[0] = 4096;
      surface.fds[0] = 17;
      surface.direct_import_required = true;
      surface.modifier = 0;  // Explicitly linear managed framebuffer.
      int imports = 0;
      int copies = 0;
      int uploads = 0;
      const auto result = egl::import_source_with_fallbacks(surface,
        [&](const auto &descriptor) {
          ++imports;
          EXPECT_EQ(&descriptor, &surface);
          return std::optional<int> {};
        },
        [&](const auto &descriptor) {
          EXPECT_EQ(imports, 1);
          EXPECT_EQ(&descriptor, &surface);
          ++copies;
          return std::optional<int> {};
        },
        [&](const auto &descriptor) {
          ++uploads;
          EXPECT_EQ(imports, 1);
          EXPECT_EQ(copies, 1);
          EXPECT_EQ(&descriptor, &surface);
          EXPECT_EQ(descriptor.width, width);
          EXPECT_EQ(descriptor.height, height);
          EXPECT_EQ(descriptor.pitches[0], pitch);
          EXPECT_EQ(descriptor.offsets[0], 4096u);
          EXPECT_EQ(descriptor.fds[0], 17);
          EXPECT_EQ(descriptor.modifier, 0u);
          return std::optional<int> {23};
        });
      EXPECT_EQ(result, 23);
      EXPECT_EQ(imports, 1);
      EXPECT_EQ(uploads, 1);
    }
  }

  TEST(DmabufSurface, FailedUnknownOrTiledManagedImportNeverUploads) {
    for (const auto modifier : {0x00ffffffffffffffULL, 0x0300000000606013ULL}) {
      egl::surface_descriptor_t surface;
      surface.direct_import_required = true;
      surface.modifier = modifier;
      int imports = 0;
      int copies = 0;
      int uploads = 0;
      const auto result = egl::import_source_with_fallbacks(surface,
        [&](const auto &) { ++imports; return std::optional<int> {}; },
        [&](const auto &) { ++copies; return std::optional<int> {}; },
        [&](const auto &) { ++uploads; return std::optional<int> {23}; });
      EXPECT_FALSE(result);
      EXPECT_EQ(imports, 1);
      EXPECT_EQ(copies, 1);
      EXPECT_EQ(uploads, 0);
    }
  }

  TEST(DmabufSurface, FailedCpuUploadRemainsAnImportFailure) {
    egl::surface_descriptor_t surface;
    int uploads = 0;
    const auto result = egl::import_source_with_fallbacks(surface,
      [](const auto &) { return std::optional<int> {}; },
      [](const auto &) { return std::optional<int> {}; },
      [&](const auto &) { ++uploads; return std::optional<int> {}; });
    EXPECT_FALSE(result);
    EXPECT_EQ(uploads, 1);
  }

  int open_frame_fd() {
    return eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  }

  void expect_closed(int fd) {
    errno = 0;
    EXPECT_EQ(fcntl(fd, F_GETFD), -1);
    EXPECT_EQ(errno, EBADF);
  }

  TEST(DmabufSurface, EmptySurfaceOwnsNoDescriptors) {
    egl::owned_surface_t surface;
    for (int fd : surface.sd.fds) {
      EXPECT_EQ(fd, -1);
    }
    egl::reset_surface(surface.sd);
  }

  TEST(DmabufSurface, FailedFrameCannotCloseReusedDescriptorDuringImageReset) {
    egl::owned_surface_t image;
    int failed_frame_fd;
    {
      egl::owned_surface_t pending;
      pending.sd.fds[0] = open_frame_fd();
      ASSERT_GE(pending.sd.fds[0], 0);
      failed_frame_fd = pending.sd.fds[0];
      // A mode change or a later-plane export failure abandons preparation.
      // Nothing has been transferred into the reusable capture image.
    }
    expect_closed(failed_frame_fd);

    egl::owned_surface_t unrelated;
    unrelated.sd.fds[0] = open_frame_fd();
    ASSERT_EQ(unrelated.sd.fds[0], failed_frame_fd);
    egl::reset_surface(image.sd);
    EXPECT_GE(fcntl(unrelated.sd.fds[0], F_GETFD), 0);
    const std::uint64_t value = 1;
    EXPECT_EQ(write(unrelated.sd.fds[0], &value, sizeof(value)), sizeof(value));
  }

  TEST(DmabufSurface, PartialMultiPlaneFailureClosesEveryAcquiredDescriptor) {
    int first;
    int second;
    {
      egl::owned_surface_t pending;
      first = pending.sd.fds[0] = open_frame_fd();
      second = pending.sd.fds[1] = open_frame_fd();
      ASSERT_GE(first, 0);
      ASSERT_GE(second, 0);
      // Preparing the third plane fails; neither of these descriptors escapes.
    }
    expect_closed(first);
    expect_closed(second);
  }

  TEST(DmabufSurface, SuccessfulTransferClosesExactlyOnce) {
    egl::owned_surface_t image;
    int frame_fd;
    {
      egl::owned_surface_t pending;
      frame_fd = pending.sd.fds[0] = open_frame_fd();
      ASSERT_GE(frame_fd, 0);
      pending.sd.width = 3840;
      pending.sd.height = 2160;
      pending.sd.pitches[0] = 15360;
      image.sd = pending.release();
      EXPECT_EQ(pending.sd.fds[0], -1);
    }
    EXPECT_GE(fcntl(frame_fd, F_GETFD), 0);
    EXPECT_EQ(image.sd.width, 3840);
    EXPECT_EQ(image.sd.height, 2160);
    EXPECT_EQ(image.sd.pitches[0], 15360u);
    egl::reset_surface(image.sd);
    expect_closed(frame_fd);

    egl::owned_surface_t unrelated;
    unrelated.sd.fds[0] = open_frame_fd();
    ASSERT_EQ(unrelated.sd.fds[0], frame_fd);
    egl::reset_surface(image.sd);
    EXPECT_GE(fcntl(unrelated.sd.fds[0], F_GETFD), 0);
  }

  TEST(DmabufSurface, PreparationExceptionClosesOnlyUnpublishedDescriptors) {
    egl::owned_surface_t image;
    int frame_fd = -1;
    EXPECT_THROW({
      egl::owned_surface_t pending;
      frame_fd = pending.sd.fds[0] = open_frame_fd();
      if (frame_fd < 0) {
        throw std::runtime_error("eventfd unavailable");
      }
      throw std::runtime_error("frame validation failed");
    }, std::runtime_error);
    ASSERT_GE(frame_fd, 0);
    expect_closed(frame_fd);
    EXPECT_EQ(image.sd.fds[0], -1);
  }

  TEST(DmabufSurface, ExceptionAfterPublicationLeavesImageAsTheOnlyOwner) {
    egl::owned_surface_t image;
    int frame_fd = -1;
    EXPECT_THROW({
      egl::owned_surface_t pending;
      frame_fd = pending.sd.fds[0] = open_frame_fd();
      if (frame_fd < 0) {
        throw std::runtime_error("eventfd unavailable");
      }
      image.sd = pending.release();
      // Cursor allocation and gamma metadata work occur after publication.
      throw std::runtime_error("later snapshot operation failed");
    }, std::runtime_error);
    ASSERT_GE(frame_fd, 0);
    EXPECT_GE(fcntl(frame_fd, F_GETFD), 0);
    egl::reset_surface(image.sd);
    expect_closed(frame_fd);
  }

  // A memfd has an inode of its own for as long as it is open, as a DMA-BUF does.
  int open_buffer_fd() {
    return memfd_create("phase-desk-host-test-buffer", MFD_CLOEXEC);
  }

  egl::surface_descriptor_t virtual_display_frame(int fd) {
    egl::surface_descriptor_t surface;
    surface.width = 2304;
    surface.height = 1536;
    surface.fourcc = 0x34325241;  // DRM_FORMAT_ARGB8888
    surface.modifier = 0;
    surface.fds[0] = fd;
    surface.pitches[0] = 9216;
    surface.offsets[0] = 0;
    surface.direct_import_required = true;
    return surface;
  }

  egl::surface_identity_t buffer_identity(std::uint64_t inode) {
    egl::surface_identity_t identity;
    identity.width = 2304;
    identity.height = 1536;
    identity.planes[0] = {true, 1, inode, 9216, 0};
    return identity;
  }

  TEST(DmabufSurface, IdentityFollowsTheBufferNotTheDescriptorNumber) {
    const int buffer = open_buffer_fd();
    const int other_buffer = open_buffer_fd();
    ASSERT_GE(buffer, 0);
    ASSERT_GE(other_buffer, 0);
    const int same_buffer_again = dup(buffer);
    ASSERT_GE(same_buffer_again, 0);

    const auto identity = egl::identify_surface(virtual_display_frame(buffer));
    ASSERT_TRUE(identity);
    EXPECT_EQ(identity, egl::identify_surface(virtual_display_frame(same_buffer_again)));
    EXPECT_NE(identity, egl::identify_surface(virtual_display_frame(other_buffer)));

    close(same_buffer_again);
    close(other_buffer);
    close(buffer);
  }

  TEST(DmabufSurface, IdentityIncludesTheLayout) {
    const int buffer = open_buffer_fd();
    ASSERT_GE(buffer, 0);
    const auto frame = virtual_display_frame(buffer);
    const auto identity = egl::identify_surface(frame);
    ASSERT_TRUE(identity);

    auto changed = frame;
    changed.pitches[0] = 9344;
    EXPECT_NE(identity, egl::identify_surface(changed));

    changed = frame;
    changed.offsets[0] = 4096;
    EXPECT_NE(identity, egl::identify_surface(changed));

    changed = frame;
    changed.modifier = 0x0100000000000001;
    EXPECT_NE(identity, egl::identify_surface(changed));

    changed = frame;
    changed.height = 1440;
    EXPECT_NE(identity, egl::identify_surface(changed));

    // A second plane in the same buffer is part of what was attached.
    changed = frame;
    changed.fds[1] = buffer;
    changed.pitches[1] = 64;
    changed.offsets[1] = 14155776;
    EXPECT_NE(identity, egl::identify_surface(changed));

    close(buffer);
  }

  TEST(DmabufSurface, FrameWithoutAReadableBufferHasNoIdentity) {
    egl::surface_descriptor_t empty;
    EXPECT_FALSE(egl::identify_surface(empty));

    const int buffer = open_buffer_fd();
    ASSERT_GE(buffer, 0);
    const auto frame = virtual_display_frame(buffer);
    close(buffer);
    EXPECT_FALSE(egl::identify_surface(frame));
  }

  TEST(DmabufSurface, CpuCacheFlushIsForCpuWrittenFramesOnGpusThatReadPastTheCaches) {
    const auto frame = virtual_display_frame(17);
    EXPECT_TRUE(egl::needs_cpu_cache_flush(frame, true, false));

    // A GPU that reads through the CPU caches sees the pixels as they are.
    EXPECT_FALSE(egl::needs_cpu_cache_flush(frame, false, false));
    // The render GPU drew this buffer itself; no CPU cache ever held it.
    EXPECT_FALSE(egl::needs_cpu_cache_flush(frame, true, true));

    // A physical display's buffer is drawn by its GPU.
    auto physical = frame;
    physical.direct_import_required = false;
    EXPECT_FALSE(egl::needs_cpu_cache_flush(physical, true, false));

    // An imported GPU buffer of unknown layout is not CPU-written memory.
    auto implicit = frame;
    implicit.modifier = 0x00ffffffffffffffULL;
    EXPECT_FALSE(egl::needs_cpu_cache_flush(implicit, true, false));
  }

  TEST(DmabufSurface, ExporterNameIsReadFromFdinfo) {
    EXPECT_EQ(egl::parse_dma_buf_exporter("pos:\t0\nflags:\t02000002\nmnt_id:\t10\nino:\t4404\nsize:\t14155776\ncount:\t7\nexp_name:\ti915\n"), "i915");
    EXPECT_EQ(egl::parse_dma_buf_exporter("exp_name:\tdrm\nname:\tframe\n"), "drm");
    EXPECT_EQ(egl::parse_dma_buf_exporter("size:\t4096\nexp_name: udmabuf"), "udmabuf");
    EXPECT_TRUE(egl::parse_dma_buf_exporter("pos:\t0\nflags:\t02\n").empty());
    EXPECT_TRUE(egl::parse_dma_buf_exporter("exp_name:\t\n").empty());
    EXPECT_TRUE(egl::parse_dma_buf_exporter("").empty());
  }

  TEST(DmabufSurface, CacheFindsEachBufferOfARingAgain) {
    egl::surface_cache_t<std::unique_ptr<int>> cache;
    EXPECT_EQ(cache.find(buffer_identity(1)), nullptr);
    cache.insert(buffer_identity(1), std::make_unique<int>(10));
    EXPECT_EQ(cache.find(buffer_identity(2)), nullptr);
    cache.insert(buffer_identity(2), std::make_unique<int>(20));

    for (int frame = 0; frame < 1000; ++frame) {
      const std::uint64_t inode = 1 + frame % 2;
      auto *found = cache.find(buffer_identity(inode));
      ASSERT_NE(found, nullptr);
      EXPECT_EQ(**found, static_cast<int>(inode) * 10);
      cache.expire();
    }
    EXPECT_EQ(cache.size(), 2U);
  }

  TEST(DmabufSurface, CacheLetsGoOfBuffersThatStopComingBack) {
    egl::surface_cache_t<int> cache;
    ASSERT_EQ(cache.find(buffer_identity(1)), nullptr);
    cache.insert(buffer_identity(1), 1);
    ASSERT_EQ(cache.find(buffer_identity(2)), nullptr);
    cache.insert(buffer_identity(2), 2);

    // The compositor now presents only the second buffer.
    for (std::uint64_t lookup = 1; lookup < egl::surface_cache_t<int>::idle_limit; ++lookup) {
      ASSERT_NE(cache.find(buffer_identity(2)), nullptr);
      cache.expire();
    }
    EXPECT_EQ(cache.size(), 2U);

    ASSERT_NE(cache.find(buffer_identity(2)), nullptr);
    cache.expire();
    EXPECT_EQ(cache.size(), 1U);
    EXPECT_EQ(cache.find(buffer_identity(1)), nullptr);
    EXPECT_NE(cache.find(buffer_identity(2)), nullptr);
  }

  TEST(DmabufSurface, FullCacheMakesRoomByDroppingTheBufferUnusedForLongest) {
    egl::surface_cache_t<int> cache;
    const auto capacity = egl::surface_cache_t<int>::capacity;
    for (std::uint64_t inode = 1; inode <= capacity; ++inode) {
      ASSERT_EQ(cache.find(buffer_identity(inode)), nullptr);
      cache.insert(buffer_identity(inode), static_cast<int>(inode));
    }
    EXPECT_EQ(cache.size(), capacity);

    // Buffer 1 is used again, which leaves buffer 2 as the one unused for longest.
    ASSERT_NE(cache.find(buffer_identity(1)), nullptr);
    ASSERT_EQ(cache.find(buffer_identity(capacity + 1)), nullptr);
    cache.insert(buffer_identity(capacity + 1), 0);

    EXPECT_EQ(cache.size(), capacity);
    EXPECT_NE(cache.find(buffer_identity(1)), nullptr);
    EXPECT_EQ(cache.find(buffer_identity(2)), nullptr);
    EXPECT_NE(cache.find(buffer_identity(capacity + 1)), nullptr);

    cache.clear();
    EXPECT_EQ(cache.size(), 0U);
  }
}  // namespace
