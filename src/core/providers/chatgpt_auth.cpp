#include "core/providers/chatgpt_auth.h"
#include "core/providers/provider.h"
#include "core/platform.h"
#include "core/util.h"

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <objbase.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <sstream>

namespace {

constexpr char issuer[] = "https://auth.openai.com";
constexpr char resource[] = "https://api.openai.com/v1";
constexpr char directScope[] = "chatgpt.tokens.use.direct";

class ProfileLock {
public:
    ProfileLock() {
        handle = CreateMutexW(nullptr, FALSE, L"Local\\FastChat.ChatGPTCredentials");
        if (!handle) return;
        const DWORD result = WaitForSingleObject(handle, 35000);
        locked = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
    }
    ~ProfileLock() {
        if (locked) ReleaseMutex(handle);
        if (handle) CloseHandle(handle);
    }
    explicit operator bool() const { return locked; }

private:
    HANDLE handle = nullptr;
    bool locked = false;
};

std::string String(const json& value, const char* name) {
    auto it = value.find(name);
    return it != value.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string EncodeUrl64(const std::string& bytes) {
    auto value = Base64Encode(bytes);
    for (char& c : value) {
        if (c == '+') c = '-';
        else if (c == '/') c = '_';
    }
    while (!value.empty() && value.back() == '=') value.pop_back();
    return value;
}

std::string DecodeUrl64(std::string value) {
    for (char& c : value) {
        if (c == '-') c = '+';
        else if (c == '_') c = '/';
    }
    while (value.size() % 4) value += '=';
    return Base64Decode(value);
}

std::string Random(size_t size) {
    std::string bytes(size, '\0');
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(size),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return {};
    return bytes;
}

std::string Sha256(const std::string& input) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string digest(32, '\0');
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    DWORD objectSize = 0, received = 0;
    bool ok = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize),
                                sizeof(objectSize), &received, 0) >= 0;
    std::vector<unsigned char> object(objectSize);
    ok = ok && BCryptCreateHash(algorithm, &hash, object.data(), objectSize, nullptr, 0, 0) >= 0 &&
         BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())), static_cast<ULONG>(input.size()), 0) >= 0 &&
         BCryptFinishHash(hash, reinterpret_cast<PUCHAR>(digest.data()), static_cast<ULONG>(digest.size()), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok ? digest : std::string();
}

std::string RecordPath(const std::string& profile) {
    if (profile.empty() || profile.find_first_not_of("0123456789abcdefABCDEF-") != std::string::npos) return {};
    return JoinPath(GetDataDir(), "chatgpt-" + profile + ".dat");
}

json ReadRecord(const std::string& path) {
    std::string stored;
    if (path.empty() || !ReadFileText(path, stored) || !StartsWith(stored, "dpapi:")) return json::object();
    return ParseJsonOrEmpty(UnprotectSecret(stored));
}

bool WriteRecord(const std::string& path, const json& record) {
    if (path.empty()) return false;
    const std::string protectedData = ProtectSecret(JsonDump(record));
    if (!StartsWith(protectedData, "dpapi:")) return false;
    const std::string temporary = path + "." + NewId() + ".tmp";
    const auto wideTemp = PathFromUtf8(temporary).wstring();
    if (WriteFileText(temporary, protectedData) &&
        MoveFileExW(wideTemp.c_str(), PathFromUtf8(path).wstring().c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(wideTemp.c_str());
    return false;
}

std::string HostId() {
    ProfileLock lock;
    if (!lock) return {};
    const std::string path = JoinPath(GetDataDir(), "chatgpt-host.dat");
    auto host = String(ReadRecord(path), "id");
    if (!host.empty()) return host;
    GUID guid{};
    wchar_t formatted[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, formatted, 40)) return {};
    host = "urn:uuid:" + WideToUtf8(std::wstring(formatted + 1, 36));
    return WriteRecord(path, {{"id", host}}) ? host : std::string();
}

std::string Form(const std::vector<std::pair<std::string, std::string>>& fields) {
    std::string result;
    for (const auto& [key, value] : fields) {
        if (!result.empty()) result += '&';
        result += UrlEncode(key) + "=" + UrlEncode(value);
    }
    return result;
}

HttpResponse AuthRequest(const char* path, std::string body, const std::atomic<bool>* cancel) {
    HttpRequest request;
    request.url = std::string(issuer) + path;
    request.cancel = cancel;
    request.connectTimeoutMs = 12000;
    request.receiveTimeoutMs = 15000;
    request.followRedirects = false;
    if (!body.empty()) {
        request.method = "POST";
        request.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
        request.body = std::move(body);
    }
    return HttpSend(request);
}

bool HasScope(const std::string& scopes, const char* expected) {
    std::istringstream stream(scopes);
    for (std::string scope; stream >> scope;) if (scope == expected) return true;
    return false;
}

bool SaveTokens(json& record, const json& tokens, std::string& error) {
    const auto expiry = tokens.find("expires_in");
    const std::string scopes = tokens.contains("scope") ? String(tokens, "scope") : String(record, "scope");
    const std::string access = String(tokens, "access_token");
    const std::string refresh = String(tokens, "refresh_token");
    if (!HasScope(scopes, directScope)) {
        error = "ChatGPT plan usage was not granted. Sign in and allow plan usage.";
        return false;
    }
    if (access.empty() || expiry == tokens.end() || !expiry->is_number_integer() || expiry->get<int64_t>() <= 0 ||
        (refresh.empty() && String(record, "refresh_token").empty())) {
        error = "ChatGPT returned an incomplete token response.";
        return false;
    }
    record["access_token"] = access;
    if (!refresh.empty()) record["refresh_token"] = refresh;
    record["scope"] = scopes;
    record["expires_at"] = NowSeconds() + expiry->get<int64_t>();
    return true;
}

bool VerifySignature(const std::string& signedText, const std::string& signature, const json& key) {
    const std::string modulus = DecodeUrl64(String(key, "n"));
    const std::string exponent = DecodeUrl64(String(key, "e"));
    const std::string hash = Sha256(signedText);
    if (modulus.size() < 256 || exponent.empty() || hash.empty() || signature.size() != modulus.size()) return false;
    BCRYPT_RSAKEY_BLOB header{BCRYPT_RSAPUBLIC_MAGIC, static_cast<ULONG>(modulus.size() * 8),
                             static_cast<ULONG>(exponent.size()), static_cast<ULONG>(modulus.size()), 0, 0};
    std::string blob(reinterpret_cast<const char*>(&header), sizeof(header));
    blob += exponent;
    blob += modulus;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE publicKey = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_RSA_ALGORITHM, nullptr, 0) < 0) return false;
    BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
    const bool ok = BCryptImportKeyPair(algorithm, nullptr, BCRYPT_RSAPUBLIC_BLOB, &publicKey,
                                       reinterpret_cast<PUCHAR>(blob.data()), static_cast<ULONG>(blob.size()), 0) >= 0 &&
                    BCryptVerifySignature(publicKey, &padding,
                        reinterpret_cast<PUCHAR>(const_cast<char*>(hash.data())), static_cast<ULONG>(hash.size()),
                        reinterpret_cast<PUCHAR>(const_cast<char*>(signature.data())),
                        static_cast<ULONG>(signature.size()), BCRYPT_PAD_PKCS1) >= 0;
    if (publicKey) BCryptDestroyKey(publicKey);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok;
}

json VerifyIdentity(const std::string& token, const std::string& client, const std::string& nonce,
                    const std::atomic<bool>* cancel) {
    const auto first = token.find('.');
    const auto last = token.rfind('.');
    if (first == std::string::npos || first == last) return {};
    const auto header = ParseJsonOrEmpty(DecodeUrl64(token.substr(0, first)));
    const auto claims = ParseJsonOrEmpty(DecodeUrl64(token.substr(first + 1, last - first - 1)));
    const auto kid = String(header, "kid");
    if (String(header, "alg") != "RS256" || kid.empty() || String(claims, "iss") != issuer ||
        String(claims, "nonce") != nonce || String(claims, "sub").empty() ||
        !claims.contains("exp") || !claims["exp"].is_number_integer() || claims["exp"].get<int64_t>() <= NowSeconds()) return {};
    const auto audience = claims.find("aud");
    if (audience == claims.end()) return {};
    if (*audience != client &&
        !(audience->is_array() && std::find(audience->begin(), audience->end(), client) != audience->end() &&
          (audience->size() == 1 || String(claims, "azp") == client))) return {};
    const auto keys = ParseJsonOrEmpty(AuthRequest("/.well-known/jwks.json", {}, cancel).body);
    for (const auto& key : keys.value("keys", json::array())) {
        if (String(key, "kid") == kid && String(key, "kty") == "RSA" &&
            VerifySignature(token.substr(0, last), DecodeUrl64(token.substr(last + 1)), key)) return claims;
    }
    return {};
}

class Loopback {
public:
    Loopback() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return;
        started = true;
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET) return;
        const BOOL exclusive = TRUE;
        if (setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0) return;
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int size = sizeof(address);
        if (bind(listener, reinterpret_cast<sockaddr*>(&address), size) == 0 &&
            listen(listener, SOMAXCONN) == 0 && getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size) == 0)
            uri = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/auth/callback";
    }

    ~Loopback() {
        if (listener != INVALID_SOCKET) closesocket(listener);
        if (started) WSACleanup();
    }

    json Callback(const std::string& state, const std::atomic<bool>* cancel) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
        while ((!cancel || !cancel->load()) && std::chrono::steady_clock::now() < deadline) {
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(listener, &readable);
            timeval wait{0, 200000};
            const int ready = select(0, &readable, nullptr, nullptr, &wait);
            if (ready < 0) break;
            if (ready == 0) continue;
            SOCKET peer = accept(listener, nullptr, nullptr);
            if (peer == INVALID_SOCKET) continue;
            DWORD timeout = 1000;
            setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
            std::string request;
            char buffer[1024];
            while (request.size() < 8192 && request.find("\r\n") == std::string::npos &&
                   (!cancel || !cancel->load()) && std::chrono::steady_clock::now() < deadline) {
                int n = recv(peer, buffer, sizeof(buffer), 0);
                if (n <= 0) break;
                request.append(buffer, n);
            }
            json fields = json::object();
            const std::string prefix = "GET /auth/callback?";
            if (StartsWith(request, prefix)) {
                const auto end = request.find(' ', prefix.size());
                if (end != std::string::npos) {
                    std::istringstream query(request.substr(prefix.size(), end - prefix.size()));
                    for (std::string part; std::getline(query, part, '&');) {
                        const auto equal = part.find('=');
                        if (equal != std::string::npos) {
                            auto key = part.substr(0, equal);
                            if (fields.contains(key)) { fields.clear(); break; }
                            fields[key] = DecodeFormValue(part.substr(equal + 1));
                        }
                    }
                }
            }
            const bool valid = String(fields, "state") == state;
            const std::string body = valid ? "Return to FastChat to finish signing in." : "This sign-in request did not match.";
            const std::string response = std::string(valid ? "HTTP/1.1 200 OK" : "HTTP/1.1 400 Bad Request") +
                "\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\n\r\n" + body;
            send(peer, response.data(), static_cast<int>(response.size()), 0);
            closesocket(peer);
            if (valid) return fields;
        }
        return {};
    }

    std::string uri;

private:
    static std::string DecodeFormValue(const std::string& encoded) {
        std::string decoded;
        for (size_t i = 0; i < encoded.size(); ++i) {
            char c = encoded[i];
            if (c == '+') c = ' ';
            else if (c == '%' && i + 2 < encoded.size() &&
                     std::isxdigit(static_cast<unsigned char>(encoded[i + 1])) &&
                     std::isxdigit(static_cast<unsigned char>(encoded[i + 2]))) {
                c = static_cast<char>(std::stoi(encoded.substr(i + 1, 2), nullptr, 16));
                i += 2;
            }
            decoded += c;
        }
        return decoded;
    }

    SOCKET listener = INVALID_SOCKET;
    bool started = false;
};

}  // namespace

bool SignInChatGPT(const std::string& profile, const std::function<bool(const std::string&)>& openBrowser,
                   const std::atomic<bool>* cancel, std::string& error) {
    const auto path = RecordPath(profile);
    const auto host = HostId();
    if (path.empty() || host.empty()) {
        error = "Could not prepare encrypted ChatGPT credential storage.";
        return false;
    }
    json record;
    {
        ProfileLock lock;
        if (!lock) { error = "ChatGPT credentials are busy."; return false; }
        record = ReadRecord(path);
    }
    const std::string savedClient = String(record, "client_id");
    const std::string state = EncodeUrl64(Random(32));
    const std::string nonce = EncodeUrl64(Random(32));
    const std::string verifier = EncodeUrl64(Random(48));
    const std::string challenge = EncodeUrl64(Sha256(verifier));
    Loopback callback;
    if (callback.uri.empty() || state.empty() || nonce.empty() || verifier.empty() || challenge.empty()) {
        error = "Could not initialize browser sign-in.";
        return false;
    }
    std::vector<std::pair<std::string, std::string>> fields = {
        {"client_id", savedClient.empty() ? "dynamic_agent_client" : savedClient}, {"ext_agent_host_id", host},
        {"redirect_uri", callback.uri}, {"response_type", "code"},
        {"scope", "openid profile email offline_access resource.invoke chatgpt.tokens.use.direct"},
        {"resource", resource}, {"state", state}, {"nonce", nonce},
        {"code_challenge_method", "S256"}, {"code_challenge", challenge}};
    if (savedClient.empty()) fields.emplace_back("agent_name_hint", "FastChat");
    else if (auto email = String(record, "email"); !email.empty()) fields.emplace_back("login_hint", std::move(email));
    if (!openBrowser(std::string(issuer) + "/api/accounts/authorize?" + Form(fields))) {
        error = "Could not open the sign-in page in your browser.";
        return false;
    }
    const auto reply = callback.Callback(state, cancel);
    if (cancel && cancel->load()) { error = "Sign-in cancelled."; return false; }
    const std::string code = String(reply, "code");
    std::string client = String(reply, "client_id");
    if (client.empty()) client = savedClient;
    if (reply.is_null() || !String(reply, "error").empty() || code.empty() || client.empty() ||
        client == "dynamic_agent_client" || (!savedClient.empty() && client != savedClient)) {
        error = "ChatGPT sign-in was declined, expired, or did not return a valid authorization.";
        return false;
    }
    auto response = AuthRequest("/api/accounts/oauth/token", Form({
        {"grant_type", "authorization_code"}, {"client_id", client}, {"code", code},
        {"code_verifier", verifier}, {"redirect_uri", callback.uri}, {"resource", resource}}), cancel);
    if (!response.Ok()) { error = "ChatGPT could not exchange the authorization code. Try signing in again."; return false; }
    const auto tokens = ParseJsonOrEmpty(response.body);
    const std::string idToken = String(tokens, "id_token");
    const auto claims = VerifyIdentity(idToken, client, nonce, cancel);
    const auto subject = String(claims, "sub");
    if (subject.empty() || (!savedClient.empty() && subject != String(record, "subject"))) {
        error = "Could not verify the identity of the selected ChatGPT account.";
        return false;
    }
    json updated = {{"client_id", client}, {"subject", subject}, {"email", String(claims, "email")}, {"id_token", idToken}};
    if (!SaveTokens(updated, tokens, error)) return false;
    ProfileLock lock;
    if (!lock) { error = "ChatGPT credentials are busy."; return false; }
    if (cancel && cancel->load()) { error = "Sign-in cancelled."; return false; }
    if (ReadRecord(path) != record) {
        error = "This ChatGPT profile changed during sign-in. Try again.";
        return false;
    }
    if (!WriteRecord(path, updated)) { error = "Could not save the encrypted ChatGPT credentials."; return false; }
    return true;
}

std::string ChatGPTAccessToken(const std::string& profile, const std::atomic<bool>* cancel, std::string& error) {
    ProfileLock lock;
    if (!lock) { error = "ChatGPT credentials are busy."; return {}; }
    const auto path = RecordPath(profile);
    json record = ReadRecord(path);
    if (!HasScope(String(record, "scope"), directScope) || String(record, "refresh_token").empty()) {
        error = "Sign in to this ChatGPT provider in Settings > Providers.";
        return {};
    }
    if (record.value("expires_at", int64_t{0}) > NowSeconds() + 90)
        return String(record, "access_token");
    auto response = AuthRequest("/api/accounts/oauth/token", Form({
        {"grant_type", "refresh_token"}, {"client_id", String(record, "client_id")},
        {"refresh_token", String(record, "refresh_token")}, {"resource", resource}}), cancel);
    if (!response.Ok()) {
        error = response.status == 400 || response.status == 401
              ? "ChatGPT authorization expired. Sign in again in Settings > Providers."
              : "Could not renew the ChatGPT session. Check your connection and retry.";
        return {};
    }
    if (!SaveTokens(record, ParseJsonOrEmpty(response.body), error)) return {};
    if (!WriteRecord(path, record)) { error = "Could not save the renewed ChatGPT session."; return {}; }
    return String(record, "access_token");
}

bool SignOutChatGPT(const std::string& profile, const std::atomic<bool>* cancel, std::string& error) {
    ProfileLock lock;
    if (!lock) { error = "ChatGPT credentials are busy."; return false; }
    const auto path = RecordPath(profile);
    auto record = ReadRecord(path);
    const auto token = String(record, "refresh_token");
    if (token.empty()) return true;
    const auto response = AuthRequest("/api/accounts/oauth/revoke", Form({
        {"token", token}, {"token_type_hint", "refresh_token"}, {"client_id", String(record, "client_id")}}), cancel);
    for (const char* key : {"id_token", "access_token", "refresh_token", "scope", "expires_at"}) record.erase(key);
    if (!WriteRecord(path, record)) { error = "Could not clear the stored ChatGPT credentials."; return false; }
    if (!response.Ok()) error = "Signed out locally. ChatGPT did not confirm revocation. You can disconnect FastChat in ChatGPT settings.";
    return true;
}

bool OpenChatGPTBrowser(const std::string& url) {
    const std::wstring address(url.begin(), url.end()); // OAuth URLs are percent encoded.
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", address.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

AccountInfo ChatGPTAccount(const std::string& profile) {
    AccountInfo info;
    info.fetchedAt = NowSeconds();
    const auto record = ReadRecord(RecordPath(profile));
    const auto email = String(record, "email");
    if (!email.empty()) info.Add("Account", email);
    info.ok = !String(record, "refresh_token").empty() && HasScope(String(record, "scope"), directScope);
    info.Add("Status", info.ok ? "Using ChatGPT plan" : "Signed out");
    info.Add("Manage usage", ChatGPTUsageUrl);
    if (info.ok) info.summary = "Using ChatGPT plan";
    return info;
}
#else
bool OpenChatGPTBrowser(const std::string&) { return false; }
bool SignInChatGPT(const std::string&, const std::function<bool(const std::string&)>&,
                   const std::atomic<bool>*, std::string& error) {
    error = "Sign in with ChatGPT is currently available on Windows.";
    return false;
}
bool SignOutChatGPT(const std::string&, const std::atomic<bool>*, std::string&) { return true; }
std::string ChatGPTAccessToken(const std::string&, const std::atomic<bool>*, std::string& error) {
    error = "Sign in with ChatGPT is currently available on Windows.";
    return {};
}
AccountInfo ChatGPTAccount(const std::string&) {
    AccountInfo info;
    info.error = "Sign in with ChatGPT is currently available on Windows.";
    return info;
}
#endif
