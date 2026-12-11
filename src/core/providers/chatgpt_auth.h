#pragma once

#include <atomic>
#include <functional>
#include <string>

struct AccountInfo;

bool SignInChatGPT(const std::string& profile, const std::function<bool(const std::string&)>& openBrowser,
                   const std::atomic<bool>* cancel, std::string& error);
bool SignOutChatGPT(const std::string& profile, const std::atomic<bool>* cancel, std::string& error);
std::string ChatGPTAccessToken(const std::string& profile, const std::atomic<bool>* cancel, std::string& error);
AccountInfo ChatGPTAccount(const std::string& profile);
bool OpenChatGPTBrowser(const std::string& url);
inline constexpr char ChatGPTUsageUrl[] = "https://chatgpt.com/settings/usage";
