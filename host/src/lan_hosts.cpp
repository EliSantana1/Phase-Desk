/**
 * @file src/lan_hosts.cpp
 * @brief Phase Desk: the other hosts on this computer's home network, for paired apps.
 */
// standard includes
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

// lib includes
#include <curl/curl.h>

// local includes
#include "config.h"
#include "httpcommon.h"
#include "lan_hosts.h"
#include "lan_hosts_text.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"

using namespace std::literals;

namespace lan_hosts {
  namespace {
    using clock = std::chrono::steady_clock;

    constexpr auto FIRST_ROUND = 3s;  // after start, and after a new host appears
    constexpr auto ROUND_EVERY = 120s;
    constexpr auto FORGET_AFTER = 10min;  // a host that has not answered for this long is dropped
    constexpr std::size_t MAX_SEEN = 64;

    /// One announcement, resolved to one address. A computer on two networks is two of these.
    struct seen_t {
      std::string name;
      std::string address;
      std::uint16_t port = 0;
      bool gone = false;  // its announcement was withdrawn
      bool answered = false;
      clock::time_point first_seen;
      clock::time_point last_answer;
      // from its status answer
      std::string host_name;
      std::string id;
      std::vector<std::string> reported;
    };

    std::mutex lock;
    std::condition_variable wake;
    std::map<std::string, seen_t> seen;  // by "address:port"
    std::string field_text;
    bool round_wanted = false;
    bool stopping = false;

    /// TEST ONLY (environment variable PD_LIST_HOSTS_ONLY, read once at start): a comma-separated
    /// list of addresses. With it set, no other address is ever asked or listed.
    std::set<std::string> only_addresses;
    std::set<std::string> said_not_asked;

    void found(const platf::publish::found_host_t &host) {
      std::lock_guard lg {lock};
      if (host.gone) {
        for (auto &[key, one] : seen) {
          if (one.name == host.name) {
            one.gone = true;
          }
        }
        return;
      }
      if (host.port == 0 || !text::private_ipv4(host.address)) {
        return;
      }
      const auto key = host.address + ':' + std::to_string(host.port);
      auto it = seen.find(key);
      if (it == seen.end()) {
        if (seen.size() >= MAX_SEEN) {
          return;
        }
        seen_t one;
        one.name = host.name;
        one.address = host.address;
        one.port = host.port;
        one.first_seen = clock::now();
        seen.emplace(key, std::move(one));
        BOOST_LOG(info) << "Home hosts: "sv << host.name << " announces itself at "sv << key;
        round_wanted = true;
        wake.notify_all();
      } else {
        it->second.name = host.name;
        it->second.gone = false;
      }
    }

    std::size_t collect(char *data, std::size_t size, std::size_t count, void *out) {
      auto &body = *static_cast<std::string *>(out);
      if (body.size() + size * count > 256 * 1024) {
        return 0;  // not a status answer: stop the transfer
      }
      body.append(data, size * count);
      return size * count;
    }

    /// GET http://address:port/serverinfo, the request every client on the network makes.
    std::optional<std::string> ask(const std::string &address, std::uint16_t port) {
      CURL *curl = curl_easy_init();
      if (!curl) {
        return std::nullopt;
      }
      std::string body;
      const auto url = "http://" + address + ':' + std::to_string(port) + "/serverinfo";
      curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
      curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1500L);
      curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 3000L);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
      curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
#if LIBCURL_VERSION_NUM >= 0x075500
      curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http");
#else
      curl_easy_setopt(curl, CURLOPT_PROTOCOLS, (long) CURLPROTO_HTTP);
#endif
      const auto result = curl_easy_perform(curl);
      long status = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
      curl_easy_cleanup(curl);
      if (result != CURLE_OK || status != 200) {
        return std::nullopt;
      }
      return body;
    }

    bool is_this_host(const std::string &address, std::uint16_t port) {
      if (port != net::map_port(nvhttp::PORT_HTTP)) {
        return false;
      }
      const auto own = platf::get_local_addresses();
      return std::find(own.begin(), own.end(), address) != own.end();
    }

    /// One round: ask every host seen, then rebuild the field.
    void round() {
      std::vector<seen_t> todo;
      {
        std::lock_guard lg {lock};
        for (const auto &[key, one] : seen) {
          todo.push_back(one);
        }
      }

      for (auto &one : todo) {
        const auto key = one.address + ':' + std::to_string(one.port);
        if (is_this_host(one.address, one.port)) {
          continue;  // our own announcement
        }
        if (!only_addresses.empty() && !only_addresses.contains(one.address)) {
          if (said_not_asked.insert(key).second) {
            BOOST_LOG(info) << "Home hosts: "sv << key << " not asked (test switch PD_LIST_HOSTS_ONLY)"sv;
          }
          continue;
        }

        const auto answer = ask(one.address, one.port);
        std::lock_guard lg {lock};
        const auto it = seen.find(key);
        if (it == seen.end()) {
          continue;
        }
        auto &kept = it->second;
        if (!answer) {
          BOOST_LOG(debug) << "Home hosts: "sv << key << " did not answer"sv;
          continue;
        }
        const auto id = text::xml_tag(*answer, "uniqueid");
        if (!text::plausible_id(id)) {
          continue;
        }
        if (!kept.answered || kept.id != id) {
          BOOST_LOG(info) << "Home hosts: asked "sv << key << ", it is "sv << text::xml_tag(*answer, "hostname") << " ("sv << id << ')';
        }
        kept.answered = true;
        kept.last_answer = clock::now();
        kept.id = id;
        kept.host_name = text::xml_tag(*answer, "hostname");
        kept.reported = text::private_addresses(text::xml_tag(*answer, "PdAddresses"));
      }

      std::lock_guard lg {lock};
      const auto now = clock::now();
      for (auto it = seen.begin(); it != seen.end();) {
        const auto &one = it->second;
        const auto since = one.answered ? one.last_answer : one.first_seen;
        const bool silent = now - since > FORGET_AFTER;
        // Withdrawn and not answering any more, or never an answer for a long time: forget it.
        if (silent && (one.gone || !one.answered)) {
          it = seen.erase(it);
        } else {
          ++it;
        }
      }

      // One entry per computer: the same id seen on two networks is one computer with two addresses.
      std::map<std::string, text::entry_t> by_id;
      for (const auto &[key, one] : seen) {
        if (!one.answered || now - one.last_answer > FORGET_AFTER || one.id == http::unique_id) {
          continue;
        }
        auto &entry = by_id[one.id];
        if (entry.id.empty()) {
          entry.id = one.id;
          entry.name = one.host_name.empty() ? one.name : one.host_name;
          entry.port = one.port;
        }
        entry.addresses.push_back(one.address);
      }
      for (const auto &[key, one] : seen) {
        const auto it = by_id.find(one.id);
        if (it != by_id.end() && one.answered) {
          // Its other networks (ZeroTier, Tailscale ...), after the addresses it was seen on.
          it->second.addresses.insert(it->second.addresses.end(), one.reported.begin(), one.reported.end());
        }
      }
      std::vector<text::entry_t> entries;
      for (auto &[id, entry] : by_id) {
        entries.push_back(std::move(entry));
      }
      auto fresh = text::field(std::move(entries));
      if (fresh != field_text) {
        BOOST_LOG(info) << "Home hosts: list for paired apps is now ["sv << fresh << ']';
        field_text = std::move(fresh);
      }
    }

    class deinit_t: public platf::deinit_t {
    public:
      deinit_t(std::unique_ptr<platf::deinit_t> watcher):
          watcher {std::move(watcher)},
          worker {[]() {
            platf::set_thread_name("lan_hosts");
            std::unique_lock ul {lock};
            auto wait = std::chrono::duration_cast<std::chrono::seconds>(FIRST_ROUND);
            while (!stopping) {
              wake.wait_for(ul, wait, []() {
                return stopping || round_wanted;
              });
              if (stopping) {
                break;
              }
              if (round_wanted) {
                // A new host appeared: let the other announcements of the same moment arrive first.
                round_wanted = false;
                wake.wait_for(ul, FIRST_ROUND, []() {
                  return stopping;
                });
                if (stopping) {
                  break;
                }
                round_wanted = false;
              }
              ul.unlock();
              round();
              ul.lock();
              wait = std::chrono::duration_cast<std::chrono::seconds>(ROUND_EVERY);
            }
          }} {
      }

      ~deinit_t() override {
        watcher.reset();  // no more calls of found()
        {
          std::lock_guard lg {lock};
          stopping = true;
        }
        wake.notify_all();
        if (worker.joinable()) {
          worker.join();
        }
      }

    private:
      std::unique_ptr<platf::deinit_t> watcher;
      std::thread worker;
    };
  }  // namespace

  std::unique_ptr<platf::deinit_t> start() {
    if (!config::sunshine.pd_list_hosts) {
      BOOST_LOG(info) << "Home hosts: listing is switched off (pd_list_hosts)"sv;
      return nullptr;
    }
    if (const char *only = std::getenv("PD_LIST_HOSTS_ONLY"); only && *only) {
      std::string_view list {only};
      while (!list.empty()) {
        const auto comma = list.find(',');
        if (const auto one = list.substr(0, comma); !one.empty()) {
          only_addresses.emplace(one);
        }
        if (comma == std::string_view::npos) {
          break;
        }
        list.remove_prefix(comma + 1);
      }
      BOOST_LOG(warning) << "Home hosts: TEST SWITCH PD_LIST_HOSTS_ONLY is set, only these addresses are asked: "sv << only;
    }
    {
      std::lock_guard lg {lock};
      stopping = false;
    }
    auto watcher = platf::publish::browse(found);
    if (!watcher) {
      BOOST_LOG(info) << "Home hosts: this computer cannot watch for other hosts, nothing is listed"sv;
      return nullptr;
    }
    BOOST_LOG(info) << "Home hosts: watching the network for other hosts"sv;
    return std::make_unique<deinit_t>(std::move(watcher));
  }

  std::string serverinfo_field() {
    std::lock_guard lg {lock};
    return field_text;
  }
}  // namespace lan_hosts
