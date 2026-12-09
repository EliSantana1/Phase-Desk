/**
 * @file src/platform/windows/portable_network.cpp
 * @brief Phase Desk Host portable: lets other computers reach it (Windows Firewall rule).
 */
// clang-format off
#include <winsock2.h>
#include <windows.h>
// clang-format on
#include <netfw.h>
#include <oleauto.h>
#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "portable_network.h"
#include "src/logging.h"

using namespace std::literals;

namespace portable_network {
  namespace {
    // The same rule "Allow network access.cmd" adds and "Remove network access.cmd" removes.
    constexpr const wchar_t *rule_name = L"Phase Desk Host (portable)";

    // Windows Firewall's COM objects (netfw.h); spelled out so no GUID library is needed.
    const CLSID clsid_policy2 = {0xE2B3C97F, 0x6AE1, 0x41AC, {0x81, 0x7A, 0xF6, 0xF9, 0x21, 0x66, 0xD7, 0xDD}};
    const IID iid_policy2 = {0x98325047, 0xC671, 0x4174, {0x8D, 0x81, 0xDE, 0xFC, 0xD3, 0xF0, 0x31, 0x86}};
    const IID iid_rule = {0xAF230D27, 0xBABA, 0x4E42, {0xAC, 0xED, 0xF5, 0x24, 0xF2, 0x2C, 0xFC, 0xE2}};
    const IID iid_enum_variant = {0x00020404, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

    std::wstring program_path() {
      std::wstring path(32768, L'\0');
      const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
      path.resize(length);
      return path;
    }

    bool same_path(const std::wstring &a, const std::wstring &b) {
      return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
    }

    std::string utf8(const std::wstring &text) {
      if (text.empty()) return {};
      const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
      std::string out(size, '\0');
      WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
      return out;
    }

    // Whether an enabled inbound "allow" rule exists for this program. Reading the rules needs
    // no administrator. Called with COM initialized.
    bool allowed(const std::wstring &program) {
      bool found = false;
      INetFwPolicy2 *policy = nullptr;
      if (FAILED(CoCreateInstance(clsid_policy2, nullptr, CLSCTX_INPROC_SERVER, iid_policy2, reinterpret_cast<void **>(&policy))) || !policy) {
        BOOST_LOG(warning) << "Portable network access: could not read Windows Firewall rules"sv;
        return false;
      }
      INetFwRules *rules = nullptr;
      IUnknown *unknown = nullptr;
      IEnumVARIANT *items = nullptr;
      if (SUCCEEDED(policy->get_Rules(&rules)) && rules && SUCCEEDED(rules->get__NewEnum(&unknown)) && unknown &&
          SUCCEEDED(unknown->QueryInterface(iid_enum_variant, reinterpret_cast<void **>(&items))) && items) {
        VARIANT item;
        VariantInit(&item);
        ULONG fetched = 0;
        while (!found && items->Next(1, &item, &fetched) == S_OK) {
          INetFwRule *rule = nullptr;
          if (item.vt == VT_DISPATCH && item.pdispVal &&
              SUCCEEDED(item.pdispVal->QueryInterface(iid_rule, reinterpret_cast<void **>(&rule))) && rule) {
            BSTR application = nullptr;
            VARIANT_BOOL enabled = VARIANT_FALSE;
            NET_FW_RULE_DIRECTION direction = NET_FW_RULE_DIR_OUT;
            NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
            if (SUCCEEDED(rule->get_ApplicationName(&application)) && application &&
                SUCCEEDED(rule->get_Enabled(&enabled)) && SUCCEEDED(rule->get_Direction(&direction)) &&
                SUCCEEDED(rule->get_Action(&action))) {
              found = enabled == VARIANT_TRUE && direction == NET_FW_RULE_DIR_IN && action == NET_FW_ACTION_ALLOW &&
                      same_path(application, program);
            }
            if (application) SysFreeString(application);
            rule->Release();
          }
          VariantClear(&item);
        }
        items->Release();
      }
      if (unknown) unknown->Release();
      if (rules) rules->Release();
      policy->Release();
      return found;
    }

    void run() {
      const std::wstring program = program_path();
      if (program.empty()) return;
      const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

      if (allowed(program)) {
        BOOST_LOG(info) << "Portable network access: allowed in Windows Firewall"sv;
      } else {
        // Asked once per program location; the answer is kept in the portable folder.
        const auto marker = std::filesystem::path(program).parent_path() / L"config" / L"network_access_asked";
        std::string asked;
        {
          std::ifstream in(marker, std::ios::binary);
          std::getline(in, asked);
        }
        if (asked == utf8(program)) {
          BOOST_LOG(info) << "Portable network access: not allowed, and already asked once for this folder (Allow network access.cmd asks again)"sv;
        } else {
          {
            std::error_code ec;
            std::filesystem::create_directories(marker.parent_path(), ec);
            std::ofstream out(marker, std::ios::binary | std::ios::trunc);
            out << utf8(program) << '\n';
          }
          wchar_t system[MAX_PATH] = {};
          GetSystemDirectoryW(system, MAX_PATH);
          const std::wstring netsh = std::wstring(system) + L"\\netsh.exe";
          const std::wstring parameters = L"advfirewall firewall add rule name=\""s + rule_name +
                                          L"\" dir=in action=allow program=\"" + program + L"\" enable=yes";
          SHELLEXECUTEINFOW request {};
          request.cbSize = sizeof(request);
          request.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
          request.lpVerb = L"runas";
          request.lpFile = netsh.c_str();
          request.lpParameters = parameters.c_str();
          request.nShow = SW_HIDE;
          BOOST_LOG(info) << "Portable network access: not allowed yet; asking Windows to allow it"sv;
          if (!ShellExecuteExW(&request)) {
            const DWORD error = GetLastError();
            if (error == ERROR_CANCELLED) {
              BOOST_LOG(info) << "Portable network access: the administrator prompt was answered No"sv;
            } else {
              BOOST_LOG(warning) << "Portable network access: could not ask Windows (error "sv << error << ')';
            }
          } else {
            if (request.hProcess) {
              WaitForSingleObject(request.hProcess, 30000);
              DWORD code = 0;
              GetExitCodeProcess(request.hProcess, &code);
              CloseHandle(request.hProcess);
              BOOST_LOG(info) << "Portable network access: netsh finished with exit code "sv << code;
            }
            BOOST_LOG(info) << "Portable network access: "sv << (allowed(program) ? "allowed in Windows Firewall"sv : "still not allowed"sv);
          }
        }
      }
      if (SUCCEEDED(com)) CoUninitialize();
    }
  }  // namespace

  void ensure_allowed() {
    std::thread(run).detach();
  }
}  // namespace portable_network
