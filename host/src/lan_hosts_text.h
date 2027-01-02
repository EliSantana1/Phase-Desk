/**
 * @file src/lan_hosts_text.h
 * @brief Phase Desk: the text side of the list of other hosts at home (no network, no platform code).
 *
 * A paired app gets the list in the HTTPS status answer, in one field:
 *
 *   <PdHosts>NAME|ID|PORT|ADDRESS,ADDRESS;NAME|ID|PORT|ADDRESS</PdHosts>
 *
 *   NAME     the computer's name, percent-encoded (every byte outside A-Z a-z 0-9 . _ - as %XX)
 *   ID       its unique id, as its own status answer gives it
 *   PORT     its HTTP port (the base port every other port is counted from)
 *   ADDRESS  private IPv4 addresses it can be reached on: where it was seen, plus the ones it reports
 *            for itself (PdAddresses), so its ZeroTier or Tailscale address is in the list too
 *
 * At most 16 computers, 8 addresses each. Clients that do not know the field ignore it.
 */
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lan_hosts::text {

  inline constexpr std::size_t MAX_HOSTS = 16;
  inline constexpr std::size_t MAX_ADDRESSES = 8;
  inline constexpr std::size_t MAX_NAME_BYTES = 96;

  struct entry_t {
    std::string name;
    std::string id;
    std::uint16_t port = 0;
    std::vector<std::string> addresses;
  };

  /// a.b.c.d in 10/8, 172.16/12, 192.168/16 or 100.64/10 (Tailscale, carrier NAT). Nothing else.
  inline bool private_ipv4(std::string_view text) {
    unsigned part[4] {};
    int index = 0;
    int digits = 0;
    for (const char ch : text) {
      if (ch >= '0' && ch <= '9') {
        part[index] = part[index] * 10 + static_cast<unsigned>(ch - '0');
        if (++digits > 3 || part[index] > 255) {
          return false;
        }
      } else if (ch == '.' && digits > 0 && index < 3) {
        ++index;
        digits = 0;
      } else {
        return false;
      }
    }
    if (index != 3 || digits == 0) {
      return false;
    }
    return part[0] == 10 ||
           (part[0] == 172 && part[1] >= 16 && part[1] <= 31) ||
           (part[0] == 192 && part[1] == 168) ||
           (part[0] == 100 && part[1] >= 64 && part[1] <= 127);
  }

  /// An id as hosts give it: hex digits and dashes, 8 to 64 characters.
  inline bool plausible_id(std::string_view id) {
    if (id.size() < 8 || id.size() > 64) {
      return false;
    }
    return std::all_of(id.begin(), id.end(), [](const char ch) {
      return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F') || ch == '-';
    });
  }

  inline std::string encode_name(std::string_view name) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : name.substr(0, MAX_NAME_BYTES)) {
      const auto byte = static_cast<unsigned char>(ch);
      const bool plain = (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
                         byte == '.' || byte == '_' || byte == '-';
      if (plain) {
        out += ch;
      } else {
        out += '%';
        out += hex[byte >> 4];
        out += hex[byte & 15];
      }
    }
    return out;
  }

  /// The text between <tag> and </tag> of a status answer, with the five XML entities resolved.
  inline std::string xml_tag(std::string_view xml, std::string_view tag) {
    const std::string open = "<" + std::string {tag} + ">";
    const std::string close = "</" + std::string {tag} + ">";
    const auto begin = xml.find(open);
    if (begin == std::string_view::npos) {
      return {};
    }
    const auto from = begin + open.size();
    const auto end = xml.find(close, from);
    if (end == std::string_view::npos) {
      return {};
    }
    std::string out;
    const auto raw = xml.substr(from, end - from);
    for (std::size_t i = 0; i < raw.size(); ++i) {
      if (raw[i] == '&') {
        static constexpr std::pair<std::string_view, char> entities[] {
          {"&amp;", '&'},
          {"&lt;", '<'},
          {"&gt;", '>'},
          {"&quot;", '"'},
          {"&apos;", '\''}
        };
        bool known = false;
        for (const auto &[entity, ch] : entities) {
          if (raw.substr(i, entity.size()) == entity) {
            out += ch;
            i += entity.size() - 1;
            known = true;
            break;
          }
        }
        if (known) {
          continue;
        }
      }
      out += raw[i];
    }
    return out;
  }

  /// "a,b,c" split, private IPv4 addresses kept.
  inline std::vector<std::string> private_addresses(std::string_view list) {
    std::vector<std::string> out;
    while (!list.empty()) {
      const auto comma = list.find(',');
      const auto one = list.substr(0, comma);
      if (private_ipv4(one)) {
        out.emplace_back(one);
      }
      if (comma == std::string_view::npos) {
        break;
      }
      list.remove_prefix(comma + 1);
    }
    return out;
  }

  /// The field's text. Entries without a plausible id, a port or a private address are left out.
  inline std::string field(std::vector<entry_t> entries) {
    std::sort(entries.begin(), entries.end(), [](const entry_t &a, const entry_t &b) {
      return a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    std::string out;
    std::size_t hosts = 0;
    for (const auto &entry : entries) {
      if (!plausible_id(entry.id) || entry.port == 0) {
        continue;
      }
      std::string addresses;
      std::size_t count = 0;
      std::vector<std::string_view> used;
      for (const auto &address : entry.addresses) {
        if (!private_ipv4(address) || std::find(used.begin(), used.end(), address) != used.end()) {
          continue;
        }
        used.emplace_back(address);
        if (!addresses.empty()) {
          addresses += ',';
        }
        addresses += address;
        if (++count >= MAX_ADDRESSES) {
          break;
        }
      }
      if (addresses.empty()) {
        continue;
      }
      if (!out.empty()) {
        out += ';';
      }
      out += encode_name(entry.name) + '|' + entry.id + '|' + std::to_string(entry.port) + '|' + addresses;
      if (++hosts >= MAX_HOSTS) {
        break;
      }
    }
    return out;
  }

}  // namespace lan_hosts::text
