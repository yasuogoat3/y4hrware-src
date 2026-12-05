#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace y4hr::bootstrapper {

bool isRobloxLaunchUri(std::wstring_view uri);
std::wstring quoteWindowsArgument(std::wstring_view argument);
enum class UriArgumentStatus { None, Valid, Invalid };
UriArgumentStatus parseRobloxUriArgument(const std::vector<std::wstring>& arguments,
                                         std::wstring& uri);

#ifdef _WIN32
struct ProtocolHandlerStatus {
    bool enabled = false;
    bool ownedByY4hrware = false;
    bool currentExecutable = false;
};

ProtocolHandlerStatus getProtocolHandlerStatus();
bool setProtocolHandlerEnabled(bool enabled, const std::filesystem::path& executable,
                               std::string& error);
bool launchRobloxUri(std::wstring_view uri, std::string& error);
#endif

}
