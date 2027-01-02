#ifdef NDEBUG
  #undef NDEBUG
#endif

// Phase Desk: the PdHosts field a paired app gets (the other hosts at home). Text rules only:
// no network and no platform code is touched here.
#include "../../src/lan_hosts_text.h"

#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

int main() {
  using namespace lan_hosts::text;

  // Addresses: private IPv4 only. Tailscale's 100.64.0.0/10 counts, public and link-local do not.
  assert(private_ipv4("192.168.1.20"));
  assert(private_ipv4("10.20.30.40"));
  assert(private_ipv4("172.16.0.1") && private_ipv4("172.31.255.254"));
  assert(private_ipv4("100.64.0.1") && private_ipv4("100.127.255.254"));
  assert(!private_ipv4("100.128.0.1") && !private_ipv4("100.63.255.255"));
  assert(!private_ipv4("172.15.0.1") && !private_ipv4("172.32.0.1"));
  assert(!private_ipv4("8.8.8.8") && !private_ipv4("169.254.10.1") && !private_ipv4("127.0.0.1"));
  assert(!private_ipv4("") && !private_ipv4("192.168.0") && !private_ipv4("192.168.0.1.5"));
  assert(!private_ipv4("192.168.0.256") && !private_ipv4("192.168..1") && !private_ipv4("192.168.0.1 "));
  assert(!private_ipv4("fd7a:115c:a1e0::12") && !private_ipv4("host.local") && !private_ipv4("1921.68.0.1"));

  // Ids as hosts give them.
  assert(plausible_id("12345678-1234-1234-1234-123456789ABC"));
  assert(plausible_id("0123456789abcdef"));
  assert(!plausible_id("") && !plausible_id("1234567") && !plausible_id("not-an-id-at-all"));
  assert(!plausible_id("12345678|1234") && !plausible_id("12345678;1234") && !plausible_id(std::string(65, 'A')));

  // Names survive any character, and cannot break the field apart.
  assert(encode_name("CachyOS") == "CachyOS");
  assert(encode_name("Ann's PC | home; 100%") == "Ann%27s%20PC%20%7C%20home%3B%20100%25");
  assert(encode_name("B\xC3\xBCro") == "B%C3%BCro");
  assert(encode_name(std::string(200, 'a')).size() == MAX_NAME_BYTES);

  // Reading a status answer.
  const std::string answer =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?><root status_code=\"200\"><hostname>Tom &amp; Ann&apos;s &lt;PC&gt;</hostname>"
    "<uniqueid>12345678-1234-1234-1234-123456789ABC</uniqueid><HttpsPort>47984</HttpsPort>"
    "<PdAddresses>192.168.1.20,10.20.30.40,8.8.8.8,junk</PdAddresses></root>";
  assert(xml_tag(answer, "hostname") == "Tom & Ann's <PC>");
  assert(xml_tag(answer, "uniqueid") == "12345678-1234-1234-1234-123456789ABC");
  assert(xml_tag(answer, "missing").empty());
  assert(xml_tag("<hostname>never closed", "hostname").empty());
  const auto reported = private_addresses(xml_tag(answer, "PdAddresses"));
  assert(reported.size() == 2 && reported[0] == "192.168.1.20" && reported[1] == "10.20.30.40");
  assert(private_addresses("").empty() && private_addresses(",,").empty());

  // The field.
  assert(field({}).empty());
  {
    entry_t laptop {"Laptop-2", "AAAAAAAA-0000-0000-0000-000000000001", 47989, {"192.168.1.21", "10.20.30.41", "192.168.1.21"}};
    entry_t work {"Work PC", "BBBBBBBB-0000-0000-0000-000000000002", 47989, {"192.168.1.22"}};
    assert(field({work, laptop}) ==
           "Laptop-2|AAAAAAAA-0000-0000-0000-000000000001|47989|192.168.1.21,10.20.30.41;"
           "Work%20PC|BBBBBBBB-0000-0000-0000-000000000002|47989|192.168.1.22");
  }
  {
    // Left out: no usable id, no port, no private address.
    entry_t bad_id {"A", "nope", 47989, {"192.168.0.2"}};
    entry_t no_port {"B", "CCCCCCCC-0000-0000-0000-000000000003", 0, {"192.168.0.3"}};
    entry_t public_only {"C", "DDDDDDDD-0000-0000-0000-000000000004", 47989, {"8.8.8.8", "169.254.1.1"}};
    assert(field({bad_id, no_port, public_only}).empty());
  }
  {
    // Limits: 8 addresses for a computer, 16 computers.
    entry_t many {"Many", "EEEEEEEE-0000-0000-0000-000000000005", 47989, {}};
    for (int i = 1; i <= 12; ++i) {
      many.addresses.push_back("10.0.0." + std::to_string(i));
    }
    const auto text = field({many});
    assert(std::count(text.begin(), text.end(), ',') == static_cast<long>(MAX_ADDRESSES) - 1);

    std::vector<entry_t> crowd;
    for (int i = 0; i < 20; ++i) {
      char id[40];
      std::snprintf(id, sizeof(id), "FFFFFFFF-0000-0000-0000-%012d", i);
      crowd.push_back({"PC" + std::to_string(100 + i), id, 47989, {"10.1.0." + std::to_string(i + 1)}});
    }
    const auto all = field(crowd);
    assert(std::count(all.begin(), all.end(), ';') == static_cast<long>(MAX_HOSTS) - 1);
  }

  std::cout << "lan hosts text: ok\n";
  return 0;
}
