/**
 * @file src/platform/windows/publish.cpp
 * @brief Definitions for Windows mDNS service registration.
 */
// platform includes
// WinSock2.h must be included before Windows.h
// clang-format off
#include <WinSock2.h>
#include <Windows.h>
// clang-format on
#include <WinDNS.h>
#include <winerror.h>

// standard includes
#include <functional>
#include <memory>
#include <mutex>
#include <string>

// local includes
#include "misc.h"
#include "src/config.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/nvhttp.h"
#include "src/platform/common.h"
#include "src/thread_safe.h"
#include "utf_utils.h"

#define _FN(x, ret, args) \
  typedef ret(*x##_fn) args; \
  static x##_fn x

using namespace std::literals;

#define __SV(quote) L##quote##sv
#define SV(quote) __SV(quote)

extern "C" {
#ifndef __MINGW32__
  constexpr auto DNS_REQUEST_PENDING = 9506L;
  constexpr auto DNS_QUERY_REQUEST_VERSION1 = 0x1;
  constexpr auto DNS_QUERY_RESULTS_VERSION1 = 0x1;
#endif

  constexpr auto SERVICE_DOMAIN = "local";
  const auto SERVICE_TYPE_DOMAIN = std::format("{}.{}"sv, platf::SERVICE_TYPE, SERVICE_DOMAIN);

#ifndef __MINGW32__
  typedef struct _DNS_SERVICE_INSTANCE {
    LPWSTR pszInstanceName;
    LPWSTR pszHostName;

    IP4_ADDRESS *ip4Address;
    IP6_ADDRESS *ip6Address;

    WORD wPort;
    WORD wPriority;
    WORD wWeight;

    // Property list
    DWORD dwPropertyCount;

    PWSTR *keys;
    PWSTR *values;

    DWORD dwInterfaceIndex;
  } DNS_SERVICE_INSTANCE, *PDNS_SERVICE_INSTANCE;
#endif

  typedef VOID WINAPI
    DNS_SERVICE_REGISTER_COMPLETE(
      _In_ DWORD Status,
      _In_ PVOID pQueryContext,
      _In_ PDNS_SERVICE_INSTANCE pInstance
    );

  typedef DNS_SERVICE_REGISTER_COMPLETE *PDNS_SERVICE_REGISTER_COMPLETE;

#ifndef __MINGW32__
  typedef struct _DNS_SERVICE_CANCEL {
    PVOID reserved;
  } DNS_SERVICE_CANCEL, *PDNS_SERVICE_CANCEL;

  typedef struct _DNS_SERVICE_REGISTER_REQUEST {
    ULONG Version;
    ULONG InterfaceIndex;
    PDNS_SERVICE_INSTANCE pServiceInstance;
    PDNS_SERVICE_REGISTER_COMPLETE pRegisterCompletionCallback;
    PVOID pQueryContext;
    HANDLE hCredentials;
    BOOL unicastEnabled;
  } DNS_SERVICE_REGISTER_REQUEST, *PDNS_SERVICE_REGISTER_REQUEST;
#endif

#ifndef __MINGW32__
  // Watching for other hosts (Phase Desk, platf::publish::browse below).
  typedef VOID WINAPI
    DNS_SERVICE_BROWSE_CALLBACK(
      _In_ DWORD Status,
      _In_ PVOID pQueryContext,
      _In_ PDNS_RECORD pDnsRecord
    );

  typedef DNS_SERVICE_BROWSE_CALLBACK *PDNS_SERVICE_BROWSE_CALLBACK;

  typedef struct _DNS_SERVICE_BROWSE_REQUEST {
    ULONG Version;
    ULONG InterfaceIndex;
    PCWSTR QueryName;
    union {
      PDNS_SERVICE_BROWSE_CALLBACK pBrowseCallback;
      PVOID pBrowseCallbackV2;
    };
    PVOID pQueryContext;
  } DNS_SERVICE_BROWSE_REQUEST, *PDNS_SERVICE_BROWSE_REQUEST;

  typedef VOID WINAPI
    DNS_SERVICE_RESOLVE_COMPLETE(
      _In_ DWORD Status,
      _In_ PVOID pQueryContext,
      _In_ PDNS_SERVICE_INSTANCE pInstance
    );

  typedef DNS_SERVICE_RESOLVE_COMPLETE *PDNS_SERVICE_RESOLVE_COMPLETE;

  typedef struct _DNS_SERVICE_RESOLVE_REQUEST {
    ULONG Version;
    ULONG InterfaceIndex;
    PWSTR QueryName;
    PDNS_SERVICE_RESOLVE_COMPLETE pResolveCompletionCallback;
    PVOID pQueryContext;
  } DNS_SERVICE_RESOLVE_REQUEST, *PDNS_SERVICE_RESOLVE_REQUEST;
#endif

  _FN(_DnsServiceBrowse, DWORD, (_In_ PDNS_SERVICE_BROWSE_REQUEST pRequest, _Inout_ PDNS_SERVICE_CANCEL pCancel));
  _FN(_DnsServiceBrowseCancel, DWORD, (_In_ PDNS_SERVICE_CANCEL pCancelHandle));
  _FN(_DnsServiceResolve, DWORD, (_In_ PDNS_SERVICE_RESOLVE_REQUEST pRequest, _Inout_opt_ PDNS_SERVICE_CANCEL pCancel));
  _FN(_DnsFree, VOID, (_In_ PVOID pData, _In_ DNS_FREE_TYPE FreeType));
  _FN(_DnsServiceFreeInstance, VOID, (_In_ PDNS_SERVICE_INSTANCE pInstance));
  _FN(_DnsServiceDeRegister, DWORD, (_In_ PDNS_SERVICE_REGISTER_REQUEST pRequest, _Inout_opt_ PDNS_SERVICE_CANCEL pCancel));
  _FN(_DnsServiceRegister, DWORD, (_In_ PDNS_SERVICE_REGISTER_REQUEST pRequest, _Inout_opt_ PDNS_SERVICE_CANCEL pCancel));
} /* extern "C" */

namespace platf::publish {
  VOID WINAPI register_cb(DWORD status, PVOID pQueryContext, PDNS_SERVICE_INSTANCE pInstance) {
    auto alarm = (safe::alarm_t<PDNS_SERVICE_INSTANCE>::element_type *) pQueryContext;

    if (status) {
      print_status("register_cb()"sv, status);
    }

    alarm->ring(pInstance);
  }

  static int service(bool enable, PDNS_SERVICE_INSTANCE &existing_instance) {
    auto alarm = safe::make_alarm<PDNS_SERVICE_INSTANCE>();

    std::wstring domain = utf_utils::from_utf8(SERVICE_TYPE_DOMAIN);

    auto hostname = platf::get_host_name();
    auto name = utf_utils::from_utf8(net::mdns_instance_name(hostname) + '.') + domain;
    auto host = utf_utils::from_utf8(hostname + ".local");

    DNS_SERVICE_INSTANCE instance {};
    instance.pszInstanceName = name.data();
    instance.wPort = net::map_port(nvhttp::PORT_HTTP);
    instance.pszHostName = host.data();

    // Setting these values ensures Windows mDNS answers comply with RFC 1035.
    // If these are unset, Windows will send a TXT record that has zero strings,
    // which is illegal. Setting them to a single empty value causes Windows to
    // send a single empty string for the TXT record, which is the correct thing
    // to do when advertising a service without any TXT strings.
    //
    // Most clients aren't strictly checking TXT record compliance with RFC 1035,
    // but Apple's mDNS resolver does and rejects the entire answer if an invalid
    // TXT record is present.
    PWCHAR keys[] = {nullptr};
    PWCHAR values[] = {nullptr};
    instance.dwPropertyCount = 1;
    instance.keys = keys;
    instance.values = values;

    DNS_SERVICE_REGISTER_REQUEST req {};
    req.Version = DNS_QUERY_REQUEST_VERSION1;
    req.pQueryContext = alarm.get();
    req.pServiceInstance = enable ? &instance : existing_instance;
    req.pRegisterCompletionCallback = register_cb;

    DNS_STATUS status {};

    if (enable) {
      status = _DnsServiceRegister(&req, nullptr);
      if (status != DNS_REQUEST_PENDING) {
        print_status("DnsServiceRegister()"sv, status);
        return -1;
      }
    } else {
      status = _DnsServiceDeRegister(&req, nullptr);
      if (status != DNS_REQUEST_PENDING) {
        print_status("DnsServiceDeRegister()"sv, status);
        return -1;
      }
    }

    alarm->wait();

    auto registered_instance = alarm->status();
    if (enable) {
      // Store this instance for later deregistration
      existing_instance = registered_instance;
    } else if (registered_instance) {
      // Deregistration was successful
      _DnsServiceFreeInstance(registered_instance);
      existing_instance = nullptr;
    }

    return registered_instance ? 0 : -1;
  }

  class mdns_registration_t: public ::platf::deinit_t {
  public:
    mdns_registration_t():
        existing_instance(nullptr) {
      if (service(true, existing_instance)) {
        BOOST_LOG(error) << "Unable to register Apollo mDNS service"sv;
        return;
      }

      BOOST_LOG(info) << "Registered Apollo mDNS service"sv;
    }

    ~mdns_registration_t() override {
      if (existing_instance) {
        if (service(false, existing_instance)) {
          BOOST_LOG(error) << "Unable to unregister Apollo mDNS service"sv;
          return;
        }

        BOOST_LOG(info) << "Unregistered Apollo mDNS service"sv;
      }
    }

  private:
    PDNS_SERVICE_INSTANCE existing_instance;
  };

  int load_funcs(HMODULE handle) {
    auto fg = util::fail_guard([handle]() {
      FreeLibrary(handle);
    });

    _DnsServiceFreeInstance = (_DnsServiceFreeInstance_fn) GetProcAddress(handle, "DnsServiceFreeInstance");
    _DnsServiceDeRegister = (_DnsServiceDeRegister_fn) GetProcAddress(handle, "DnsServiceDeRegister");
    _DnsServiceRegister = (_DnsServiceRegister_fn) GetProcAddress(handle, "DnsServiceRegister");

    if (!(_DnsServiceFreeInstance && _DnsServiceDeRegister && _DnsServiceRegister)) {
      BOOST_LOG(error) << "mDNS service not available in dnsapi.dll"sv;
      return -1;
    }

    fg.disable();
    return 0;
  }

  std::unique_ptr<::platf::deinit_t> start() {
    HMODULE handle = LoadLibrary("dnsapi.dll");

    if (!handle || load_funcs(handle)) {
      BOOST_LOG(error) << "Couldn't load dnsapi.dll, You'll need to add PC manually from Moonlight"sv;
      return nullptr;
    }

    return std::make_unique<mdns_registration_t>();
  }

  // ---- Phase Desk: watching for other hosts (src/lan_hosts.h) ----
  //
  // DnsServiceBrowse reports the names of the hosts that announce themselves, DnsServiceResolve
  // gives each one's address and port. Both are asynchronous and call back on system threads.
  // Written from Microsoft's reference (windns.h: DnsServiceBrowse, DNS_SERVICE_BROWSE_REQUEST,
  // DNS_SERVICE_BROWSE_CALLBACK, DnsServiceResolve, DNS_SERVICE_RESOLVE_REQUEST,
  // DNS_SERVICE_RESOLVE_COMPLETE, DnsServiceBrowseCancel): the browse callback's records are
  // ours to free (DnsRecordListFree, which is DnsFree with DnsFreeRecordList), the resolved
  // instance is ours to free (DnsServiceFreeInstance), a cancel handle stays valid until the
  // query is cancelled.
  namespace watch {
    std::mutex lock;
    std::function<void(const found_host_t &)> found;  // empty once watching has stopped

    void report(const found_host_t &host) {
      std::function<void(const found_host_t &)> call;
      {
        std::lock_guard lg {lock};
        call = found;
      }
      if (call) {
        call(host);
      }
    }

    /// "My\\032PC._nvstream._tcp.local" -> "My PC": the instance name without the service type,
    /// with DNS escapes (\\DDD decimal, \\X literal) resolved.
    std::string instance_name(std::wstring_view full) {
      const auto type = utf_utils::from_utf8('.' + SERVICE_TYPE_DOMAIN);
      if (full.size() > type.size() &&
          CompareStringOrdinal(full.data() + (full.size() - type.size()), static_cast<int>(type.size()), type.data(), static_cast<int>(type.size()), TRUE) == CSTR_EQUAL) {
        full.remove_suffix(type.size());
      }
      std::wstring name;
      for (std::size_t i = 0; i < full.size(); ++i) {
        if (full[i] == L'\\' && i + 1 < full.size()) {
          const auto digit = [&](std::size_t at) {
            return at < full.size() && full[at] >= L'0' && full[at] <= L'9';
          };
          if (digit(i + 1) && digit(i + 2) && digit(i + 3)) {
            name += static_cast<wchar_t>((full[i + 1] - L'0') * 100 + (full[i + 2] - L'0') * 10 + (full[i + 3] - L'0'));
            i += 3;
          } else {
            name += full[++i];
          }
        } else {
          name += full[i];
        }
      }
      return utf_utils::to_utf8(name);
    }

    struct resolve_t {
      std::wstring name;  // the query's name has to outlive the call
      DNS_SERVICE_CANCEL cancel {};
    };

    VOID WINAPI resolve_cb(DWORD status, PVOID context, PDNS_SERVICE_INSTANCE instance) {
      std::unique_ptr<resolve_t> resolve {static_cast<resolve_t *>(context)};
      if (!instance) {
        return;
      }
      if (status == ERROR_SUCCESS && resolve && instance->ip4Address && instance->wPort) {
        // IP4_ADDRESS is in network byte order: its bytes in memory are the address's parts.
        const auto part = reinterpret_cast<const unsigned char *>(instance->ip4Address);
        report(found_host_t {
          instance_name(resolve->name),
          std::format("{}.{}.{}.{}", part[0], part[1], part[2], part[3]),
          instance->wPort,
          false
        });
      }
      _DnsServiceFreeInstance(instance);
    }

    VOID WINAPI browse_cb(DWORD status, PVOID, PDNS_RECORD records) {
      if (!records) {
        return;
      }
      // DNS-SD hands out wide-character records whatever character set this build uses.
      for (auto record = reinterpret_cast<PDNS_RECORDW>(records); record; record = record->pNext) {
        if (status != ERROR_SUCCESS || record->wType != DNS_TYPE_PTR || !record->Data.PTR.pNameHost) {
          continue;
        }
        std::wstring full {record->Data.PTR.pNameHost};
        if (record->dwTtl == 0) {
          // A goodbye: the host withdrew its announcement.
          report(found_host_t {instance_name(full), {}, 0, true});
          continue;
        }
        auto resolve = std::make_unique<resolve_t>();
        resolve->name = std::move(full);
        DNS_SERVICE_RESOLVE_REQUEST request {};
        request.Version = DNS_QUERY_REQUEST_VERSION1;
        request.InterfaceIndex = 0;
        request.QueryName = resolve->name.data();
        request.pResolveCompletionCallback = resolve_cb;
        request.pQueryContext = resolve.get();
        if (_DnsServiceResolve(&request, &resolve->cancel) == DNS_REQUEST_PENDING) {
          resolve.release();  // resolve_cb owns it now
        }
      }
      _DnsFree(records, DnsFreeRecordList);
    }

    class deinit_t: public ::platf::deinit_t {
    public:
      std::wstring query;
      DNS_SERVICE_BROWSE_REQUEST request {};
      DNS_SERVICE_CANCEL cancel {};
      bool running = false;

      ~deinit_t() override {
        {
          std::lock_guard lg {lock};
          found = nullptr;
        }
        if (running) {
          _DnsServiceBrowseCancel(&cancel);
        }
      }
    };
  }  // namespace watch

  std::unique_ptr<::platf::deinit_t> browse(std::function<void(const found_host_t &)> found) {
    if (!found) {
      return nullptr;
    }
    HMODULE handle = LoadLibrary("dnsapi.dll");
    if (!handle) {
      return nullptr;
    }
    _DnsServiceBrowse = (_DnsServiceBrowse_fn) GetProcAddress(handle, "DnsServiceBrowse");
    _DnsServiceBrowseCancel = (_DnsServiceBrowseCancel_fn) GetProcAddress(handle, "DnsServiceBrowseCancel");
    _DnsServiceResolve = (_DnsServiceResolve_fn) GetProcAddress(handle, "DnsServiceResolve");
    _DnsFree = (_DnsFree_fn) GetProcAddress(handle, "DnsFree");
    _DnsServiceFreeInstance = (_DnsServiceFreeInstance_fn) GetProcAddress(handle, "DnsServiceFreeInstance");
    if (!(_DnsServiceBrowse && _DnsServiceBrowseCancel && _DnsServiceResolve && _DnsFree && _DnsServiceFreeInstance)) {
      BOOST_LOG(info) << "Watching for other hosts is not available in dnsapi.dll"sv;
      FreeLibrary(handle);
      return nullptr;
    }

    auto watcher = std::make_unique<watch::deinit_t>();
    watcher->query = utf_utils::from_utf8(SERVICE_TYPE_DOMAIN);
    {
      std::lock_guard lg {watch::lock};
      watch::found = std::move(found);
    }
    watcher->request.Version = DNS_QUERY_REQUEST_VERSION1;
    watcher->request.InterfaceIndex = 0;
    watcher->request.QueryName = watcher->query.c_str();
    watcher->request.pBrowseCallback = watch::browse_cb;
    watcher->request.pQueryContext = nullptr;

    const auto status = _DnsServiceBrowse(&watcher->request, &watcher->cancel);
    if (status != DNS_REQUEST_PENDING) {
      print_status("DnsServiceBrowse()"sv, status);
      std::lock_guard lg {watch::lock};
      watch::found = nullptr;
      return nullptr;
    }
    watcher->running = true;
    return watcher;
  }
}  // namespace platf::publish
