/**
 * @file src/platform/linux/dmabuf_surface.h
 * @brief DMA-BUF descriptors and ownership during capture preparation.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <poll.h>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace egl {
  inline constexpr std::uint64_t IMPLICIT_DMA_BUF_MODIFIER = 0x00ffffffffffffffULL;

  struct surface_descriptor_t {
    int width {};
    int height {};
    int fds[4] {-1, -1, -1, -1};
    std::uint32_t fourcc {};
    std::uint64_t modifier {};
    std::uint32_t pitches[4] {};
    std::uint32_t offsets[4] {};
    bool direct_import_required {};
  };

  inline bool wait_for_source(const surface_descriptor_t &source) {
    if (source.fds[0] < 0) {
      return false;
    }
    std::array<pollfd, 4> fds {};
    for (std::size_t i = 0; i < fds.size(); ++i) {
      fds[i] = {source.fds[i], POLLIN, 0};
    }
    // Wait on each live plane, since an RGB modifier can have auxiliary planes.
    for (auto &plane : fds) {
      if (plane.fd < 0) {
        continue;
      }
      int ready;
      do {
        ready = poll(&plane, 1, 1000);
      } while (ready < 0 && errno == EINTR);
      if (ready <= 0 || !(plane.revents & POLLIN) || (plane.revents & (POLLERR | POLLHUP | POLLNVAL))) {
        return false;
      }
    }
    return true;
  }

  inline std::string describe_surface_layout(const surface_descriptor_t &surface) {
    std::ostringstream description;
    description << "width=" << surface.width
                << " height=" << surface.height
                << " fourcc=0x" << std::hex << surface.fourcc
                << " modifier=0x" << surface.modifier
                << std::dec;

    std::size_t fd_slot_count = 0;
    for (const int fd : surface.fds) {
      fd_slot_count += static_cast<std::size_t>(fd >= 0);
    }

    description << " fd_slot_count=" << fd_slot_count << " fd_slots=[";
    bool first_fd_slot = true;
    for (std::size_t slot = 0; slot < std::size(surface.fds); ++slot) {
      if (surface.fds[slot] < 0) {
        continue;
      }
      if (!first_fd_slot) {
        description << ',';
      }
      first_fd_slot = false;
      description << slot << "{pitch=" << surface.pitches[slot]
                  << ",offset=" << surface.offsets[slot] << '}';
    }
    description << ']';
    return description.str();
  }

  inline bool can_cpu_upload_surface(const surface_descriptor_t &surface) noexcept {
    // Managed imports retain the exporter's layout. An implicit modifier is
    // unknown, so those bytes cannot safely be read as linear pixels.
    return surface.modifier == 0 ||
      (surface.modifier == IMPLICIT_DMA_BUF_MODIFIER && !surface.direct_import_required);
  }

  // Keep the producer's descriptor intact for all three attempts. CPU access
  // is only valid when we know how to interpret the original pixel layout.
  template<class Import, class Snapshot, class Upload>
  auto import_source_with_fallbacks(const surface_descriptor_t &surface, Import &&import, Snapshot &&snapshot, Upload &&upload) {
    auto result = import(surface);
    if (!result) {
      result = snapshot(surface);
    }
    if (!result && can_cpu_upload_surface(surface)) {
      result = upload(surface);
    }
    return result;
  }

  /**
   * Kernel identity and layout of the buffer behind one capture frame.
   *
   * A compositor presents from a small ring of buffers, so the same few
   * buffers come back frame after frame, each time under new descriptor
   * numbers. A DMA-BUF keeps one inode for as long as any descriptor to it is
   * open, which is what tells a returning buffer from a new one.
   */
  struct surface_identity_t {
    struct plane_t {
      bool present {};
      std::uint64_t device {};
      std::uint64_t inode {};
      std::uint32_t pitch {};
      std::uint32_t offset {};

      bool operator==(const plane_t &) const = default;
    };

    int width {};
    int height {};
    std::uint32_t fourcc {};
    std::uint64_t modifier {};
    std::array<plane_t, 4> planes {};

    bool operator==(const surface_identity_t &) const = default;
  };

  /** Identify the buffer a descriptor refers to; empty when it cannot be told apart from others. */
  inline std::optional<surface_identity_t> identify_surface(const surface_descriptor_t &surface) noexcept {
    if (surface.fds[0] < 0) {
      return std::nullopt;
    }

    surface_identity_t identity;
    identity.width = surface.width;
    identity.height = surface.height;
    identity.fourcc = surface.fourcc;
    identity.modifier = surface.modifier;
    for (std::size_t plane = 0; plane < std::size(surface.fds); ++plane) {
      if (surface.fds[plane] < 0) {
        continue;
      }

      struct stat status {};
      if (fstat(surface.fds[plane], &status) != 0) {
        return std::nullopt;
      }
      identity.planes[plane] = {
        true,
        static_cast<std::uint64_t>(status.st_dev),
        static_cast<std::uint64_t>(status.st_ino),
        surface.pitches[plane],
        surface.offsets[plane],
      };
    }
    return identity;
  }

  /**
   * Whether a frame's pixels must be written out of the CPU caches before the
   * render device reads them.
   *
   * A compositor with no GPU path to a virtual display copies every frame into
   * the display's own memory with the CPU. Most GPUs read memory through the
   * CPU caches and see those pixels at once. An Intel GPU without a shared
   * last-level cache reads main memory directly: pixels still held in a CPU
   * cache are invisible to it, and it would encode parts of an older frame.
   * A buffer the render driver exported itself was drawn by that GPU and never
   * passed through a CPU cache.
   */
  inline bool needs_cpu_cache_flush(const surface_descriptor_t &surface, bool render_device_bypasses_cpu_cache, bool exported_by_render_driver) noexcept {
    return render_device_bypasses_cpu_cache &&
           surface.direct_import_required &&
           !exported_by_render_driver &&
           can_cpu_upload_surface(surface);
  }

  /** Name of the driver that exported a DMA-BUF, taken from the text of its fdinfo file. */
  inline std::string_view parse_dma_buf_exporter(std::string_view fdinfo) noexcept {
    constexpr std::string_view key = "exp_name:";
    constexpr std::string_view blanks = " \t\r";

    std::size_t line_start = 0;
    while (line_start < fdinfo.size()) {
      auto line_end = fdinfo.find('\n', line_start);
      if (line_end == std::string_view::npos) {
        line_end = fdinfo.size();
      }

      auto line = fdinfo.substr(line_start, line_end - line_start);
      if (line.starts_with(key)) {
        line.remove_prefix(key.size());
        const auto first = line.find_first_not_of(blanks);
        if (first == std::string_view::npos) {
          return {};
        }
        const auto last = line.find_last_not_of(blanks);
        return line.substr(first, last - first + 1);
      }
      line_start = line_end + 1;
    }
    return {};
  }

  /**
   * Remembers what was built for each buffer of a compositor's ring.
   *
   * An entry is dropped once `idle_limit` lookups have gone by without its
   * buffer, which lets go of buffers a compositor has stopped presenting. No
   * lookups happen while the screen is still, so nothing is dropped then. When
   * the cache is full, the entry unused for longest makes room.
   */
  template<class Resource>
  class surface_cache_t {
  public:
    static constexpr std::size_t capacity = 8;
    static constexpr std::uint64_t idle_limit = 240;

    /**
     * Find what was built for a buffer, counting this as one lookup.
     * The result stays valid until the next insert(), expire() or clear().
     */
    Resource *find(const surface_identity_t &identity) {
      ++lookups;
      for (auto &entry : entries) {
        if (entry.identity == identity) {
          entry.last_used = lookups;
          return &entry.resource;
        }
      }
      return nullptr;
    }

    /**
     * Keep a resource for the buffer of the latest lookup.
     * The result stays valid until the next insert(), expire() or clear().
     */
    Resource &insert(const surface_identity_t &identity, Resource &&resource) {
      if (entries.size() >= capacity) {
        entries.erase(std::ranges::min_element(entries, {}, &entry_t::last_used));
      }
      entries.push_back(entry_t {identity, std::move(resource), lookups});
      return entries.back().resource;
    }

    /** Drop what was built for buffers that have stopped coming back. */
    void expire() {
      std::erase_if(entries, [this](const entry_t &entry) {
        return lookups - entry.last_used > idle_limit;
      });
    }

    void clear() {
      entries.clear();
    }

    std::size_t size() const {
      return entries.size();
    }

  private:
    struct entry_t {
      surface_identity_t identity;
      Resource resource;
      std::uint64_t last_used;
    };

    std::vector<entry_t> entries;
    std::uint64_t lookups {};
  };

  inline void reset_surface(surface_descriptor_t &surface) noexcept {
    for (auto &fd : surface.fds) {
      if (fd >= 0) {
        close(fd);
        fd = -1;
      }
    }
  }

  // Keep a partially prepared frame private until capture has validated it.
  // Publishing raw FD numbers while another owner can close them makes a
  // later image reset close unrelated descriptors that reused those numbers.
  class owned_surface_t {
  public:
    owned_surface_t() = default;
    owned_surface_t(const owned_surface_t &) = delete;
    owned_surface_t &operator=(const owned_surface_t &) = delete;

    ~owned_surface_t() {
      reset_surface(sd);
    }

    surface_descriptor_t release() noexcept {
      auto result = sd;
      std::fill_n(sd.fds, 4, -1);
      return result;
    }

    surface_descriptor_t sd;
  };
}  // namespace egl
