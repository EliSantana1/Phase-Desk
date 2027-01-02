/**
 * @file src/platform/linux/publish.cpp
 * @brief Definitions for publishing services on Linux.
 * @note Adapted from https://www.avahi.org/doxygen/html/client-publish-service_8c-example.html
 */
// standard includes
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

// local includes
#include "misc.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/nvhttp.h"
#include "src/platform/common.h"
#include "src/utility.h"

using namespace std::literals;

namespace avahi {

  /**
   * @brief Error codes used by avahi.
   */
  enum err_e {
    OK = 0,  ///< OK
    ERR_FAILURE = -1,  ///< Generic error code
    ERR_BAD_STATE = -2,  ///< Object was in a bad state
    ERR_INVALID_HOST_NAME = -3,  ///< Invalid host name
    ERR_INVALID_DOMAIN_NAME = -4,  ///< Invalid domain name
    ERR_NO_NETWORK = -5,  ///< No suitable network protocol available
    ERR_INVALID_TTL = -6,  ///< Invalid DNS TTL
    ERR_IS_PATTERN = -7,  ///< RR key is pattern
    ERR_COLLISION = -8,  ///< Name collision
    ERR_INVALID_RECORD = -9,  ///< Invalid RR

    ERR_INVALID_SERVICE_NAME = -10,  ///< Invalid service name
    ERR_INVALID_SERVICE_TYPE = -11,  ///< Invalid service type
    ERR_INVALID_PORT = -12,  ///< Invalid port number
    ERR_INVALID_KEY = -13,  ///< Invalid key
    ERR_INVALID_ADDRESS = -14,  ///< Invalid address
    ERR_TIMEOUT = -15,  ///< Timeout reached
    ERR_TOO_MANY_CLIENTS = -16,  ///< Too many clients
    ERR_TOO_MANY_OBJECTS = -17,  ///< Too many objects
    ERR_TOO_MANY_ENTRIES = -18,  ///< Too many entries
    ERR_OS = -19,  ///< OS error

    ERR_ACCESS_DENIED = -20,  ///< Access denied
    ERR_INVALID_OPERATION = -21,  ///< Invalid operation
    ERR_DBUS_ERROR = -22,  ///< An unexpected D-Bus error occurred
    ERR_DISCONNECTED = -23,  ///< Daemon connection failed
    ERR_NO_MEMORY = -24,  ///< Memory exhausted
    ERR_INVALID_OBJECT = -25,  ///< The object passed to this function was invalid
    ERR_NO_DAEMON = -26,  ///< Daemon not running
    ERR_INVALID_INTERFACE = -27,  ///< Invalid interface
    ERR_INVALID_PROTOCOL = -28,  ///< Invalid protocol
    ERR_INVALID_FLAGS = -29,  ///< Invalid flags

    ERR_NOT_FOUND = -30,  ///< Not found
    ERR_INVALID_CONFIG = -31,  ///< Configuration error
    ERR_VERSION_MISMATCH = -32,  ///< Version mismatch
    ERR_INVALID_SERVICE_SUBTYPE = -33,  ///< Invalid service subtype
    ERR_INVALID_PACKET = -34,  ///< Invalid packet
    ERR_INVALID_DNS_ERROR = -35,  ///< Invalid DNS return code
    ERR_DNS_FORMERR = -36,  ///< DNS Error: Form error
    ERR_DNS_SERVFAIL = -37,  ///< DNS Error: Server Failure
    ERR_DNS_NXDOMAIN = -38,  ///< DNS Error: No such domain
    ERR_DNS_NOTIMP = -39,  ///< DNS Error: Not implemented

    ERR_DNS_REFUSED = -40,  ///< DNS Error: Operation refused
    ERR_DNS_YXDOMAIN = -41,  ///< TODO
    ERR_DNS_YXRRSET = -42,  ///< TODO
    ERR_DNS_NXRRSET = -43,  ///< TODO
    ERR_DNS_NOTAUTH = -44,  ///< DNS Error: Not authorized
    ERR_DNS_NOTZONE = -45,  ///< TODO
    ERR_INVALID_RDATA = -46,  ///< Invalid RDATA
    ERR_INVALID_DNS_CLASS = -47,  ///< Invalid DNS class
    ERR_INVALID_DNS_TYPE = -48,  ///< Invalid DNS type
    ERR_NOT_SUPPORTED = -49,  ///< Not supported

    ERR_NOT_PERMITTED = -50,  ///< Operation not permitted
    ERR_INVALID_ARGUMENT = -51,  ///< Invalid argument
    ERR_IS_EMPTY = -52,  ///< Is empty
    ERR_NO_CHANGE = -53,  ///< The requested operation is invalid because it is redundant

    ERR_MAX = -54  ///< TODO
  };

  constexpr auto IF_UNSPEC = -1;

  enum proto {
    PROTO_INET = 0,  ///< IPv4
    PROTO_INET6 = 1,  ///< IPv6
    PROTO_UNSPEC = -1  ///< Unspecified/all protocol(s)
  };

  enum ServerState {
    SERVER_INVALID,  ///< Invalid state (initial)
    SERVER_REGISTERING,  ///< Host RRs are being registered
    SERVER_RUNNING,  ///< All host RRs have been established
    SERVER_COLLISION,  ///< There is a collision with a host RR. All host RRs have been withdrawn, the user should set a new host name via avahi_server_set_host_name()
    SERVER_FAILURE  ///< Some fatal failure happened, the server is unable to proceed
  };

  enum ClientState {
    CLIENT_S_REGISTERING = SERVER_REGISTERING,  ///< Server state: REGISTERING
    CLIENT_S_RUNNING = SERVER_RUNNING,  ///< Server state: RUNNING
    CLIENT_S_COLLISION = SERVER_COLLISION,  ///< Server state: COLLISION
    CLIENT_FAILURE = 100,  ///< Some kind of error happened on the client side
    CLIENT_CONNECTING = 101  ///< We're still connecting. This state is only entered when AVAHI_CLIENT_NO_FAIL has been passed to avahi_client_new() and the daemon is not yet available.
  };

  enum EntryGroupState {
    ENTRY_GROUP_UNCOMMITED,  ///< The group has not yet been committed, the user must still call avahi_entry_group_commit()
    ENTRY_GROUP_REGISTERING,  ///< The entries of the group are currently being registered
    ENTRY_GROUP_ESTABLISHED,  ///< The entries have successfully been established
    ENTRY_GROUP_COLLISION,  ///< A name collision for one of the entries in the group has been detected, the entries have been withdrawn
    ENTRY_GROUP_FAILURE  ///< Some kind of failure happened, the entries have been withdrawn
  };

  enum ClientFlags {
    CLIENT_IGNORE_USER_CONFIG = 1,  ///< Don't read user configuration
    CLIENT_NO_FAIL = 2  ///< Don't fail if the daemon is not available when avahi_client_new() is called, instead enter CLIENT_CONNECTING state and wait for the daemon to appear
  };

  /**
   * @brief Flags for publishing functions.
   */
  enum PublishFlags {
    PUBLISH_UNIQUE = 1,  ///< For raw records: The RRset is intended to be unique
    PUBLISH_NO_PROBE = 2,  ///< For raw records: Though the RRset is intended to be unique no probes shall be sent
    PUBLISH_NO_ANNOUNCE = 4,  ///< For raw records: Do not announce this RR to other hosts
    PUBLISH_ALLOW_MULTIPLE = 8,  ///< For raw records: Allow multiple local records of this type, even if they are intended to be unique
    PUBLISH_NO_REVERSE = 16,  ///< For address records: don't create a reverse (PTR) entry
    PUBLISH_NO_COOKIE = 32,  ///< For service records: do not implicitly add the local service cookie to TXT data
    PUBLISH_UPDATE = 64,  ///< Update existing records instead of adding new ones
    PUBLISH_USE_WIDE_AREA = 128,  ///< Register the record using wide area DNS (i.e. unicast DNS update)
    PUBLISH_USE_MULTICAST = 256  ///< Register the record using multicast DNS
  };

  using IfIndex = int;
  using Protocol = int;

  struct EntryGroup;
  struct Poll;
  struct SimplePoll;
  struct Client;

  typedef void (*ClientCallback)(Client *, ClientState, void *userdata);
  typedef void (*EntryGroupCallback)(EntryGroup *g, EntryGroupState state, void *userdata);

  typedef void (*free_fn)(void *);

  typedef Client *(*client_new_fn)(const Poll *poll_api, ClientFlags flags, ClientCallback callback, void *userdata, int *error);
  typedef void (*client_free_fn)(Client *);
  typedef char *(*alternative_service_name_fn)(char *);

  typedef Client *(*entry_group_get_client_fn)(EntryGroup *);

  typedef EntryGroup *(*entry_group_new_fn)(Client *, EntryGroupCallback, void *userdata);
  typedef int (*entry_group_add_service_fn)(
    EntryGroup *group,
    IfIndex interface,
    Protocol protocol,
    PublishFlags flags,
    const char *name,
    const char *type,
    const char *domain,
    const char *host,
    uint16_t port,
    ...
  );

  typedef int (*entry_group_is_empty_fn)(EntryGroup *);
  typedef int (*entry_group_reset_fn)(EntryGroup *);
  typedef int (*entry_group_commit_fn)(EntryGroup *);

  typedef char *(*strdup_fn)(const char *);
  typedef char *(*strerror_fn)(int);
  typedef int (*client_errno_fn)(Client *);

  typedef Poll *(*simple_poll_get_fn)(SimplePoll *);
  typedef int (*simple_poll_loop_fn)(SimplePoll *);
  typedef void (*simple_poll_quit_fn)(SimplePoll *);
  typedef SimplePoll *(*simple_poll_new_fn)();
  typedef void (*simple_poll_free_fn)(SimplePoll *);

  free_fn free;
  client_new_fn client_new;
  client_free_fn client_free;
  alternative_service_name_fn alternative_service_name;
  entry_group_get_client_fn entry_group_get_client;
  entry_group_new_fn entry_group_new;
  entry_group_add_service_fn entry_group_add_service;
  entry_group_is_empty_fn entry_group_is_empty;
  entry_group_reset_fn entry_group_reset;
  entry_group_commit_fn entry_group_commit;
  strdup_fn strdup;
  strerror_fn strerror;
  client_errno_fn client_errno;
  simple_poll_get_fn simple_poll_get;
  simple_poll_loop_fn simple_poll_loop;
  simple_poll_quit_fn simple_poll_quit;
  simple_poll_new_fn simple_poll_new;
  simple_poll_free_fn simple_poll_free;

  // Watching for other hosts (Phase Desk, platf::publish::browse below).
  struct ServiceBrowser;
  struct ServiceResolver;
  struct Address;
  struct StringList;

  enum BrowserEvent {
    BROWSER_NEW,  ///< A service appeared
    BROWSER_REMOVE,  ///< A service was withdrawn
    BROWSER_CACHE_EXHAUSTED,  ///< Everything from the cache has been reported
    BROWSER_ALL_FOR_NOW,  ///< No more events are expected for now
    BROWSER_FAILURE  ///< Browsing failed
  };

  enum ResolverEvent {
    RESOLVER_FOUND,  ///< The service was resolved
    RESOLVER_FAILURE  ///< Resolving failed
  };

  using LookupFlags = int;
  using LookupResultFlags = int;

  typedef void (*ServiceBrowserCallback)(ServiceBrowser *b, IfIndex interface, Protocol protocol, BrowserEvent event, const char *name, const char *type, const char *domain, LookupResultFlags flags, void *userdata);
  typedef void (*ServiceResolverCallback)(ServiceResolver *r, IfIndex interface, Protocol protocol, ResolverEvent event, const char *name, const char *type, const char *domain, const char *host_name, const Address *a, uint16_t port, StringList *txt, LookupResultFlags flags, void *userdata);

  typedef ServiceBrowser *(*service_browser_new_fn)(Client *client, IfIndex interface, Protocol protocol, const char *type, const char *domain, LookupFlags flags, ServiceBrowserCallback callback, void *userdata);
  typedef ServiceResolver *(*service_resolver_new_fn)(Client *client, IfIndex interface, Protocol protocol, const char *name, const char *type, const char *domain, Protocol aprotocol, LookupFlags flags, ServiceResolverCallback callback, void *userdata);
  typedef int (*service_resolver_free_fn)(ServiceResolver *);
  typedef char *(*address_snprint_fn)(char *ret_s, size_t length, const Address *a);

  service_browser_new_fn service_browser_new;
  service_resolver_new_fn service_resolver_new;
  service_resolver_free_fn service_resolver_free;
  address_snprint_fn address_snprint;

  int init_common() {
    static void *handle {nullptr};
    static bool funcs_loaded = false;

    if (funcs_loaded) {
      return 0;
    }

    if (!handle) {
      handle = dyn::handle({"libavahi-common.so.3", "libavahi-common.so"});
      if (!handle) {
        return -1;
      }
    }

    std::vector<std::tuple<dyn::apiproc *, const char *>> funcs {
      {(dyn::apiproc *) &alternative_service_name, "avahi_alternative_service_name"},
      {(dyn::apiproc *) &free, "avahi_free"},
      {(dyn::apiproc *) &strdup, "avahi_strdup"},
      {(dyn::apiproc *) &strerror, "avahi_strerror"},
      {(dyn::apiproc *) &simple_poll_get, "avahi_simple_poll_get"},
      {(dyn::apiproc *) &simple_poll_loop, "avahi_simple_poll_loop"},
      {(dyn::apiproc *) &simple_poll_quit, "avahi_simple_poll_quit"},
      {(dyn::apiproc *) &simple_poll_new, "avahi_simple_poll_new"},
      {(dyn::apiproc *) &simple_poll_free, "avahi_simple_poll_free"},
    };

    if (dyn::load(handle, funcs)) {
      return -1;
    }

    funcs_loaded = true;
    return 0;
  }

  int init_client() {
    if (init_common()) {
      return -1;
    }

    static void *handle {nullptr};
    static bool funcs_loaded = false;

    if (funcs_loaded) {
      return 0;
    }

    if (!handle) {
      handle = dyn::handle({"libavahi-client.so.3", "libavahi-client.so"});
      if (!handle) {
        return -1;
      }
    }

    std::vector<std::tuple<dyn::apiproc *, const char *>> funcs {
      {(dyn::apiproc *) &client_new, "avahi_client_new"},
      {(dyn::apiproc *) &client_free, "avahi_client_free"},
      {(dyn::apiproc *) &entry_group_get_client, "avahi_entry_group_get_client"},
      {(dyn::apiproc *) &entry_group_new, "avahi_entry_group_new"},
      {(dyn::apiproc *) &entry_group_add_service, "avahi_entry_group_add_service"},
      {(dyn::apiproc *) &entry_group_is_empty, "avahi_entry_group_is_empty"},
      {(dyn::apiproc *) &entry_group_reset, "avahi_entry_group_reset"},
      {(dyn::apiproc *) &entry_group_commit, "avahi_entry_group_commit"},
      {(dyn::apiproc *) &client_errno, "avahi_client_errno"},
    };

    if (dyn::load(handle, funcs)) {
      return -1;
    }

    funcs_loaded = true;
    return 0;
  }

  /// The calls for watching, loaded apart from the publishing ones so a missing one cannot stop publishing.
  int init_browse() {
    if (init_client()) {
      return -1;
    }

    static bool funcs_loaded = false;
    if (funcs_loaded) {
      return 0;
    }

    void *common = dyn::handle({"libavahi-common.so.3", "libavahi-common.so"});
    void *client = dyn::handle({"libavahi-client.so.3", "libavahi-client.so"});
    if (!common || !client) {
      return -1;
    }

    std::vector<std::tuple<dyn::apiproc *, const char *>> common_funcs {
      {(dyn::apiproc *) &address_snprint, "avahi_address_snprint"},
    };
    std::vector<std::tuple<dyn::apiproc *, const char *>> client_funcs {
      {(dyn::apiproc *) &service_browser_new, "avahi_service_browser_new"},
      {(dyn::apiproc *) &service_resolver_new, "avahi_service_resolver_new"},
      {(dyn::apiproc *) &service_resolver_free, "avahi_service_resolver_free"},
    };
    if (dyn::load(common, common_funcs) || dyn::load(client, client_funcs)) {
      return -1;
    }

    funcs_loaded = true;
    return 0;
  }
}  // namespace avahi

namespace platf::publish {

  template<class T>
  void free(T *p) {
    avahi::free(p);
  }

  template<class T>
  using ptr_t = util::safe_ptr<T, free<T>>;
  using client_t = util::dyn_safe_ptr<avahi::Client, &avahi::client_free>;
  using poll_t = util::dyn_safe_ptr<avahi::SimplePoll, &avahi::simple_poll_free>;

  avahi::EntryGroup *group = nullptr;

  poll_t poll;
  client_t client;

  ptr_t<char> name;

  void create_services(avahi::Client *c);

  void entry_group_callback(avahi::EntryGroup *g, avahi::EntryGroupState state, void *) {
    group = g;

    switch (state) {
      case avahi::ENTRY_GROUP_ESTABLISHED:
        BOOST_LOG(info) << "Avahi service " << name.get() << " successfully established.";
        break;
      case avahi::ENTRY_GROUP_COLLISION:
        name.reset(avahi::alternative_service_name(name.get()));

        BOOST_LOG(info) << "Avahi service name collision, renaming service to " << name.get();

        create_services(avahi::entry_group_get_client(g));
        break;
      case avahi::ENTRY_GROUP_FAILURE:
        BOOST_LOG(error) << "Avahi entry group failure: " << avahi::strerror(avahi::client_errno(avahi::entry_group_get_client(g)));
        avahi::simple_poll_quit(poll.get());
        break;
      case avahi::ENTRY_GROUP_UNCOMMITED:
      case avahi::ENTRY_GROUP_REGISTERING:;
    }
  }

  void create_services(avahi::Client *c) {
    int ret;

    auto fg = util::fail_guard([]() {
      avahi::simple_poll_quit(poll.get());
    });

    if (!group) {
      if (!(group = avahi::entry_group_new(c, entry_group_callback, nullptr))) {
        BOOST_LOG(error) << "avahi::entry_group_new() failed: "sv << avahi::strerror(avahi::client_errno(c));
        return;
      }
    }

    if (avahi::entry_group_is_empty(group)) {
      BOOST_LOG(info) << "Adding avahi service "sv << name.get();

      ret = avahi::entry_group_add_service(
        group,
        avahi::IF_UNSPEC,
        avahi::PROTO_UNSPEC,
        avahi::PublishFlags(0),
        name.get(),
        platf::SERVICE_TYPE.data(),
        nullptr,
        nullptr,
        net::map_port(nvhttp::PORT_HTTP),
        nullptr
      );

      if (ret < 0) {
        if (ret == avahi::ERR_COLLISION) {
          // A service name collision with a local service happened. Let's pick a new name
          name.reset(avahi::alternative_service_name(name.get()));
          BOOST_LOG(info) << "Service name collision, renaming service to "sv << name.get();

          avahi::entry_group_reset(group);

          create_services(c);

          fg.disable();
          return;
        }

        BOOST_LOG(error) << "Failed to add "sv << platf::SERVICE_TYPE << " service: "sv << avahi::strerror(ret);
        return;
      }

      ret = avahi::entry_group_commit(group);
      if (ret < 0) {
        BOOST_LOG(error) << "Failed to commit entry group: "sv << avahi::strerror(ret);
        return;
      }
    }

    fg.disable();
  }

  void client_callback(avahi::Client *c, avahi::ClientState state, void *) {
    switch (state) {
      case avahi::CLIENT_S_RUNNING:
        create_services(c);
        break;
      case avahi::CLIENT_FAILURE:
        // Phase Desk: the avahi service was stopped or restarted (a system update does that).
        // start() connects again; this host must not stay invisible until its own restart.
        BOOST_LOG(warning) << "The avahi service is gone ("sv << avahi::strerror(avahi::client_errno(c))
                           << "). This host is announced again as soon as it is back."sv;
        avahi::simple_poll_quit(poll.get());
        break;
      case avahi::CLIENT_S_COLLISION:
      case avahi::CLIENT_S_REGISTERING:
        if (group) {
          avahi::entry_group_reset(group);
        }
        break;
      case avahi::CLIENT_CONNECTING:;
    }
  }

  std::atomic<bool> announce_stopping {false};
  std::mutex announce_lock;  // guards the lifetime of poll against deinit_t

  /// Announces this host until it is stopped. Whenever the avahi daemon goes away, or is not
  /// there yet, it waits and connects again.
  void announce() {
    platf::set_thread_name("publish::avahi");
    while (!announce_stopping) {
      {
        std::lock_guard lg {announce_lock};
        poll.reset(avahi::simple_poll_new());
      }
      if (!poll) {
        BOOST_LOG(error) << "Failed to create simple poll object."sv;
        return;
      }
      int error = 0;
      // NO_FAIL: wait for the daemon instead of failing when it is not there yet.
      client.reset(avahi::client_new(avahi::simple_poll_get(poll.get()), avahi::CLIENT_NO_FAIL, client_callback, nullptr, &error));
      if (!client) {
        BOOST_LOG(warning) << "Could not connect to the avahi service: "sv << avahi::strerror(error);
      } else if (!announce_stopping) {
        avahi::simple_poll_loop(poll.get());
      }
      // The poll loop no longer services this client. Its entry group is owned by the client,
      // so never retain a dangling group.
      client.reset();
      group = nullptr;
      {
        std::lock_guard lg {announce_lock};
        poll.reset();
      }
      for (int i = 0; i < 50 && !announce_stopping; ++i) {
        std::this_thread::sleep_for(100ms);
      }
    }
  }

  class deinit_t: public ::platf::deinit_t {
  public:
    std::thread poll_thread;

    deinit_t(std::thread poll_thread):
        poll_thread {std::move(poll_thread)} {
    }

    ~deinit_t() override {
      announce_stopping = true;
      {
        std::lock_guard lg {announce_lock};
        if (poll) {
          avahi::simple_poll_quit(poll.get());
        }
      }

      if (poll_thread.joinable()) {
        poll_thread.join();
      }
    }
  };

  [[nodiscard]] std::unique_ptr<::platf::deinit_t> start() {
    if (avahi::init_client()) {
      return nullptr;
    }

    auto instance_name = net::mdns_instance_name(platf::get_host_name());
    name.reset(avahi::strdup(instance_name.c_str()));

    announce_stopping = false;
    return std::make_unique<deinit_t>(std::thread {announce});
  }

  // ---- Phase Desk: watching for other hosts (src/lan_hosts.h) ----
  //
  // The watcher has its own avahi client and its own poll loop. It works with announcing switched
  // off, it announces nothing itself, and when the avahi daemon goes away it waits and connects
  // again instead of ending.
  namespace watch {
    std::function<void(const found_host_t &)> found;
    std::atomic<bool> stopping {false};
    std::mutex poll_lock;
    avahi::SimplePoll *poll = nullptr;  // while the loop runs
    bool browsing = false;

    void quit_loop() {
      std::lock_guard lg {poll_lock};
      if (poll) {
        avahi::simple_poll_quit(poll);
      }
    }

    void resolve_callback(avahi::ServiceResolver *r, avahi::IfIndex, avahi::Protocol, avahi::ResolverEvent event, const char *name, const char *, const char *, const char *, const avahi::Address *a, uint16_t port, avahi::StringList *, avahi::LookupResultFlags, void *) {
      if (event == avahi::RESOLVER_FOUND && name && a && found) {
        char address[64] {};  // AVAHI_ADDRESS_STR_MAX is 40
        if (avahi::address_snprint(address, sizeof(address), a)) {
          found(found_host_t {name, address, port, false});
        }
      }
      avahi::service_resolver_free(r);
    }

    void browse_callback(avahi::ServiceBrowser *, avahi::IfIndex interface, avahi::Protocol protocol, avahi::BrowserEvent event, const char *name, const char *type, const char *domain, avahi::LookupResultFlags, void *userdata) {
      auto c = static_cast<avahi::Client *>(userdata);
      switch (event) {
        case avahi::BROWSER_NEW:
          // IPv4 addresses only; the resolver frees itself in its callback.
          if (!avahi::service_resolver_new(c, interface, protocol, name, type, domain, avahi::PROTO_INET, 0, resolve_callback, nullptr)) {
            BOOST_LOG(debug) << "Could not resolve "sv << (name ? name : "") << ": "sv << avahi::strerror(avahi::client_errno(c));
          }
          break;
        case avahi::BROWSER_REMOVE:
          if (name && found) {
            found(found_host_t {name, {}, 0, true});
          }
          break;
        case avahi::BROWSER_FAILURE:
          BOOST_LOG(debug) << "Watching for hosts failed: "sv << avahi::strerror(avahi::client_errno(c));
          quit_loop();
          break;
        case avahi::BROWSER_CACHE_EXHAUSTED:
        case avahi::BROWSER_ALL_FOR_NOW:;
      }
    }

    void client_callback(avahi::Client *c, avahi::ClientState state, void *) {
      switch (state) {
        case avahi::CLIENT_S_RUNNING:
        case avahi::CLIENT_S_COLLISION:
        case avahi::CLIENT_S_REGISTERING:
          // Any of these means the daemon is there. The browser belongs to the client and goes with it.
          if (!browsing) {
            browsing = avahi::service_browser_new(c, avahi::IF_UNSPEC, avahi::PROTO_UNSPEC, platf::SERVICE_TYPE.data(), nullptr, 0, browse_callback, c) != nullptr;
            if (!browsing) {
              BOOST_LOG(debug) << "Could not watch for hosts: "sv << avahi::strerror(avahi::client_errno(c));
            }
          }
          break;
        case avahi::CLIENT_FAILURE:
          BOOST_LOG(debug) << "Watching for hosts: "sv << avahi::strerror(avahi::client_errno(c));
          quit_loop();
          break;
        case avahi::CLIENT_CONNECTING:;
      }
    }

    void run() {
      platf::set_thread_name("publish::browse");
      while (!stopping) {
        poll_t loop {avahi::simple_poll_new()};
        if (!loop) {
          break;
        }
        {
          std::lock_guard lg {poll_lock};
          poll = loop.get();
        }
        browsing = false;
        int error = 0;
        // NO_FAIL: wait for the daemon instead of failing when it is not there yet.
        client_t watcher {avahi::client_new(avahi::simple_poll_get(loop.get()), avahi::CLIENT_NO_FAIL, client_callback, nullptr, &error)};
        if (watcher && !stopping) {
          avahi::simple_poll_loop(loop.get());
        }
        {
          std::lock_guard lg {poll_lock};
          poll = nullptr;
        }
        watcher.reset();  // frees its browser and resolvers
        loop.reset();
        // The daemon went away, or was never there: try again in ten seconds.
        for (int i = 0; i < 100 && !stopping; ++i) {
          std::this_thread::sleep_for(100ms);
        }
      }
    }

    class deinit_t: public ::platf::deinit_t {
    public:
      std::thread thread;

      explicit deinit_t(std::thread thread):
          thread {std::move(thread)} {
      }

      ~deinit_t() override {
        stopping = true;
        quit_loop();
        if (thread.joinable()) {
          thread.join();
        }
        found = nullptr;
      }
    };
  }  // namespace watch

  [[nodiscard]] std::unique_ptr<::platf::deinit_t> browse(std::function<void(const found_host_t &)> found) {
    if (!found || avahi::init_browse()) {
      return nullptr;
    }
    watch::found = std::move(found);
    watch::stopping = false;
    return std::make_unique<watch::deinit_t>(std::thread {watch::run});
  }
}  // namespace platf::publish
