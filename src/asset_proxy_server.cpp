#include "asset_proxy_server.hpp"

#ifdef _WIN32

#include <nlohmann/json.hpp>

#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <climits>
#include <limits>
#include <map>
#include <exception>
#include <sstream>
#include <string_view>
#include <vector>

#include <ws2tcpip.h>
#include <winhttp.h>

namespace y4hr::assets {
namespace {

using json = nlohmann::json;
constexpr size_t kMaxHeaderBytes = 64 * 1024;
constexpr size_t kMaxRequestBodyBytes = 8 * 1024 * 1024;
constexpr size_t kMaxResponseBodyBytes = 128 * 1024 * 1024;
constexpr const char* kAssetHost = "assetdelivery.roblox.com";

std::string opensslError(const char* action) {
    std::ostringstream message;
    message << action;
    const unsigned long code = ERR_get_error();
    if (code) {
        std::array<char, 256> text{};
        ERR_error_string_n(code, text.data(), text.size());
        message << ": " << text.data();
    }
    return message.str();
}

std::string bioString(BIO* bio) {
    BUF_MEM* memory = nullptr;
    BIO_get_mem_ptr(bio, &memory);
    return memory && memory->data ? std::string(memory->data, memory->length) : std::string{};
}

bool writeFile(const std::filesystem::path& path, const std::string& text) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    const auto pending = path.wstring() + L".new";
    {
        std::ofstream output(pending, std::ios::binary | std::ios::trunc);
        if (!output || !output.write(text.data(), static_cast<std::streamsize>(text.size()))) return false;
        output.flush();
        if (!output) return false;
    }
    if (!MoveFileExW(pending.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(pending, error);
        return false;
    }
    return true;
}

std::string readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

EVP_PKEY* generateRsaKey(int bits) {
    EVP_PKEY_CTX* context = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
    if (!context) return nullptr;
    EVP_PKEY* key = nullptr;
    const bool ok = EVP_PKEY_keygen_init(context) > 0 &&
                    EVP_PKEY_CTX_set_rsa_keygen_bits(context, bits) > 0 &&
                    EVP_PKEY_keygen(context, &key) > 0;
    EVP_PKEY_CTX_free(context);
    if (!ok) {
        EVP_PKEY_free(key);
        return nullptr;
    }
    return key;
}

bool addCertificateExtension(X509* certificate, X509* issuer, int nid, const char* value) {
    X509V3_CTX context{};
    X509V3_set_ctx(&context, issuer, certificate, nullptr, nullptr, 0);
    X509_EXTENSION* extension = X509V3_EXT_conf_nid(
        nullptr, &context, nid, const_cast<char*>(value));
    if (!extension) return false;
    const bool ok = X509_add_ext(certificate, extension, -1) == 1;
    X509_EXTENSION_free(extension);
    return ok;
}

bool generateCertificateAuthority(EVP_PKEY** keyOut, X509** certificateOut) {
    EVP_PKEY* key = generateRsaKey(3072);
    X509* certificate = X509_new();
    if (!key || !certificate) {
        EVP_PKEY_free(key);
        X509_free(certificate);
        return false;
    }
    X509_NAME* subject = X509_get_subject_name(certificate);
    const bool ok =
        X509_set_version(certificate, 2) == 1 &&
        ASN1_INTEGER_set(X509_get_serialNumber(certificate), 1) == 1 &&
        X509_gmtime_adj(X509_getm_notBefore(certificate), 0) != nullptr &&
        X509_gmtime_adj(X509_getm_notAfter(certificate), 10L * 365 * 24 * 60 * 60) != nullptr &&
        X509_set_pubkey(certificate, key) == 1 &&
        X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
            reinterpret_cast<const unsigned char*>("Y4hrware Local Asset Proxy CA"),
            -1, -1, 0) == 1 &&
        X509_set_issuer_name(certificate, subject) == 1 &&
        addCertificateExtension(certificate, certificate, NID_basic_constraints,
                                "critical,CA:TRUE,pathlen:0") &&
        addCertificateExtension(certificate, certificate, NID_key_usage,
                                "critical,keyCertSign,cRLSign") &&
        addCertificateExtension(certificate, certificate, NID_subject_key_identifier, "hash") &&
        X509_sign(certificate, key, EVP_sha256()) > 0;
    if (!ok) {
        EVP_PKEY_free(key);
        X509_free(certificate);
        return false;
    }
    *keyOut = key;
    *certificateOut = certificate;
    return true;
}

bool loadOrCreateCertificateAuthority(const std::filesystem::path& directory,
                                      EVP_PKEY** keyOut, X509** certificateOut,
                                      std::string& error) {
    const auto keyPath = directory / L"ca-key.pem";
    const auto certificatePath = directory / L"ca-cert.pem";
    if (std::filesystem::exists(keyPath) && std::filesystem::exists(certificatePath)) {
        const std::string keyText = readFile(keyPath);
        const std::string certificateText = readFile(certificatePath);
        BIO* keyBio = BIO_new_mem_buf(keyText.data(), static_cast<int>(keyText.size()));
        BIO* certificateBio = BIO_new_mem_buf(certificateText.data(),
                                               static_cast<int>(certificateText.size()));
        EVP_PKEY* key = keyBio ? PEM_read_bio_PrivateKey(keyBio, nullptr, nullptr, nullptr) : nullptr;
        X509* certificate = certificateBio
            ? PEM_read_bio_X509(certificateBio, nullptr, nullptr, nullptr)
            : nullptr;
        BIO_free(keyBio);
        BIO_free(certificateBio);
        if (key && certificate && X509_check_private_key(certificate, key) == 1) {
            *keyOut = key;
            *certificateOut = certificate;
            return true;
        }
        EVP_PKEY_free(key);
        X509_free(certificate);
        error = "The saved local proxy certificate or private key is invalid.";
        return false;
    }

    EVP_PKEY* key = nullptr;
    X509* certificate = nullptr;
    if (!generateCertificateAuthority(&key, &certificate)) {
        error = opensslError("Could not generate the local asset proxy certificate authority");
        return false;
    }
    BIO* keyBio = BIO_new(BIO_s_mem());
    BIO* certificateBio = BIO_new(BIO_s_mem());
    const bool serialized = keyBio && certificateBio &&
        PEM_write_bio_PrivateKey(keyBio, key, nullptr, nullptr, 0, nullptr, nullptr) == 1 &&
        PEM_write_bio_X509(certificateBio, certificate) == 1;
    const std::string keyText = serialized ? bioString(keyBio) : std::string{};
    const std::string certificateText = serialized ? bioString(certificateBio) : std::string{};
    BIO_free(keyBio);
    BIO_free(certificateBio);
    if (!serialized || !writeFile(keyPath, keyText) || !writeFile(certificatePath, certificateText)) {
        EVP_PKEY_free(key);
        X509_free(certificate);
        error = "Could not save the local asset proxy certificate. Check LocalAppData permissions.";
        return false;
    }
    *keyOut = key;
    *certificateOut = certificate;
    return true;
}

std::string certificatePem(X509* certificate) {
    BIO* bio = BIO_new(BIO_s_mem());
    if (!bio || PEM_write_bio_X509(bio, certificate) != 1) {
        BIO_free(bio);
        return {};
    }
    std::string result = bioString(bio);
    BIO_free(bio);
    return result;
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

bool sendSocket(SOCKET socket, const char* data, size_t length) {
    while (length) {
        const int sent = send(socket, data,
            static_cast<int>(std::min(length, static_cast<size_t>(std::numeric_limits<int>::max()))), 0);
        if (sent <= 0) return false;
        data += sent;
        length -= static_cast<size_t>(sent);
    }
    return true;
}

bool readSocketHeader(SOCKET socket, std::string& header) {
    while (header.size() <= kMaxHeaderBytes) {
        char next = 0;
        const int received = recv(socket, &next, 1, 0);
        if (received <= 0) return false;
        header.push_back(next);
        if (header.find("\r\n\r\n") != std::string::npos) return true;
    }
    return false;
}

SOCKET connectRemote(const std::string& host, const std::string& port) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &addresses) != 0) return INVALID_SOCKET;
    SOCKET connected = INVALID_SOCKET;
    for (addrinfo* address = addresses; address; address = address->ai_next) {
        SOCKET candidate = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (candidate == INVALID_SOCKET) continue;
        DWORD timeout = 15000;
        setsockopt(candidate, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        setsockopt(candidate, SOL_SOCKET, SO_SNDTIMEO,
                   reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        if (connect(candidate, address->ai_addr, static_cast<int>(address->ai_addrlen)) == 0) {
            connected = candidate;
            break;
        }
        closesocket(candidate);
    }
    freeaddrinfo(addresses);
    return connected;
}

void relaySockets(SOCKET left, SOCKET right) {
    auto relay = [](SOCKET source, SOCKET destination) {
        std::array<char, 16 * 1024> buffer{};
        for (;;) {
            const int received = recv(source, buffer.data(), static_cast<int>(buffer.size()), 0);
            if (received <= 0) break;
            if (!sendSocket(destination, buffer.data(), static_cast<size_t>(received))) break;
        }
        shutdown(destination, SD_SEND);
    };
    std::thread upstreamToClient(relay, right, left);
    relay(left, right);
    upstreamToClient.join();
}

std::string headerValue(const std::string& headers, const std::string& name) {
    std::istringstream lines(headers);
    std::string line;
    const std::string target = lower(name);
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if (colon != std::string::npos && lower(line.substr(0, colon)) == target) {
            size_t value = colon + 1;
            while (value < line.size() && (line[value] == ' ' || line[value] == '\t')) ++value;
            return line.substr(value);
        }
    }
    return {};
}

bool writeSsl(SSL* ssl, const std::string& data) {
    size_t offset = 0;
    while (offset < data.size()) {
        const int count = SSL_write(ssl, data.data() + offset,
            static_cast<int>(std::min(data.size() - offset, static_cast<size_t>(INT_MAX))));
        if (count <= 0) return false;
        offset += static_cast<size_t>(count);
    }
    return true;
}

bool readSslRequest(SSL* ssl, std::string& message) {
    std::array<char, 8192> buffer{};
    size_t headerEnd = std::string::npos;
    size_t bodyLength = 0;
    while (message.size() <= kMaxRequestBodyBytes + kMaxHeaderBytes) {
        const int received = SSL_read(ssl, buffer.data(), static_cast<int>(buffer.size()));
        if (received <= 0) return false;
        message.append(buffer.data(), static_cast<size_t>(received));
        if (headerEnd == std::string::npos) {
            headerEnd = message.find("\r\n\r\n");
            if (headerEnd == std::string::npos) {
                if (message.size() > kMaxHeaderBytes) return false;
                continue;
            }
            const std::string headers = message.substr(0, headerEnd + 2);
            const std::string length = headerValue(headers, "Content-Length");
            if (!length.empty()) {
                try {
                    bodyLength = static_cast<size_t>(std::stoull(length));
                } catch (...) {
                    return false;
                }
                if (bodyLength > kMaxRequestBodyBytes) return false;
            } else if (!headerValue(headers, "Transfer-Encoding").empty()) {
                return false;
            }
        }
        if (headerEnd != std::string::npos &&
            message.size() >= headerEnd + 4 + bodyLength) return true;
    }
    return false;
}

std::wstring utf8Wide(const std::string& value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                         value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), result.data(), size);
    return result;
}

std::string jsonString(const json& value) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_integer()) return std::to_string(value.get<long long>());
    return {};
}

int jsonInteger(const json& value) {
    if (value.is_number_integer()) return value.get<int>();
    if (value.is_string()) {
        try { return std::stoi(value.get<std::string>()); } catch (...) {}
    }
    return 0;
}

std::string findAssetId(const json& item) {
    if (!item.is_object()) return {};
    for (const char* key : {"assetId", "targetId"}) {
        const auto found = item.find(key);
        if (found != item.end()) {
            const std::string id = jsonString(*found);
            if (!id.empty() && std::all_of(id.begin(), id.end(), [](unsigned char ch) {
                    return std::isdigit(ch) != 0;
                })) return id;
        }
    }
    return {};
}

int findAssetType(const json& item) {
    if (!item.is_object()) return 0;
    for (const char* key : {"assetTypeId", "typeId"}) {
        const auto found = item.find(key);
        if (found != item.end()) return jsonInteger(*found);
    }
    return 0;
}

using RequestAssets = std::unordered_map<std::string, std::pair<std::string, int>>;

void collectRequestAssets(const json& value, RequestAssets& requests) {
    if (value.is_array()) {
        for (const auto& child : value) collectRequestAssets(child, requests);
        return;
    }
    if (!value.is_object()) return;
    const auto requestIdField = value.find("requestId");
    const std::string requestId = requestIdField != value.end()
        ? jsonString(*requestIdField) : std::string{};
    const std::string assetId = findAssetId(value);
    const int typeId = findAssetType(value);
    if (!requestId.empty() && !assetId.empty() && typeId > 0) {
        requests[requestId] = {assetId, typeId};
    }
    for (auto it = value.begin(); it != value.end(); ++it) {
        if (it.value().is_object() || it.value().is_array()) collectRequestAssets(it.value(), requests);
    }
}

bool rewriteAssetLocations(json& value, const RequestAssets& requests,
                           const std::unordered_map<std::string, Replacement>& replacements,
                           size_t& changed) {
    if (value.is_array()) {
        bool any = false;
        for (auto& child : value) any = rewriteAssetLocations(child, requests, replacements, changed) || any;
        return any;
    }
    if (!value.is_object()) return false;
    bool modified = false;
    auto location = value.find("location");
    if (location != value.end() && location->is_string()) {
        std::string assetId = findAssetId(value);
        int assetTypeId = findAssetType(value);
        const auto requestIdField = value.find("requestId");
        if (requestIdField != value.end()) {
            const std::string requestId = jsonString(*requestIdField);
            const auto request = requests.find(requestId);
            if (request != requests.end()) {
                if (assetId.empty()) assetId = request->second.first;
                if (assetTypeId == 0) assetTypeId = request->second.second;
            }
        }
        if (assetTypeId != 3 && isSupportedAssetType(assetTypeId)) {
            const auto replacement = replacements.find(assetId);
            if (replacement != replacements.end() &&
                (replacement->second.assetTypeId == 0 ||
                 replacement->second.assetTypeId == assetTypeId)) {
                *location = std::string("https://") + kAssetHost +
                            "/__y4hrware/asset/" + assetId;
                ++changed;
                modified = true;
            }
        }
    }
    for (auto it = value.begin(); it != value.end(); ++it) {
        if (it.key() != "location" && (it.value().is_object() || it.value().is_array())) {
            modified = rewriteAssetLocations(it.value(), requests, replacements, changed) || modified;
        }
    }
    return modified;
}

std::unordered_map<std::string, Replacement> replacementMap(const Configuration& configuration) {
    std::unordered_map<std::string, Replacement> result;
    if (!configuration.enabled) return result;
    result.reserve(configuration.replacements.size());
    for (const auto& replacement : configuration.replacements) {
        result.emplace(replacement.assetId, replacement);
    }
    return result;
}

struct ParsedRequest {
    std::string method;
    std::string target;
    std::string version;
    std::string headers;
    std::string body;
};

bool parseRequest(const std::string& message, ParsedRequest& request) {
    const size_t headerEnd = message.find("\r\n\r\n");
    if (headerEnd == std::string::npos) return false;
    const size_t lineEnd = message.find("\r\n");
    if (lineEnd == std::string::npos || lineEnd > headerEnd) return false;
    std::istringstream firstLine(message.substr(0, lineEnd));
    if (!(firstLine >> request.method >> request.target >> request.version)) return false;
    request.headers = message.substr(lineEnd + 2, headerEnd - lineEnd);
    request.body = message.substr(headerEnd + 4);
    return true;
}

bool parseHttpProxyTarget(const std::string& target, std::string& host,
                          std::string& port, std::string& path) {
    if (target.compare(0, 7, "http://") != 0) return false;
    const size_t authorityStart = 7;
    const size_t pathStart = target.find_first_of("/?#", authorityStart);
    const std::string authority = target.substr(
        authorityStart, pathStart == std::string::npos ? std::string::npos : pathStart - authorityStart);
    if (authority.empty() || authority.find('@') != std::string::npos) return false;

    host.clear();
    port = "80";
    if (authority.front() == '[') {
        const size_t closingBracket = authority.find(']');
        if (closingBracket == std::string::npos) return false;
        host = authority.substr(1, closingBracket - 1);
        const std::string suffix = authority.substr(closingBracket + 1);
        if (!suffix.empty()) {
            if (suffix.front() != ':' || suffix.size() == 1) return false;
            port = suffix.substr(1);
        }
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            if (authority.find(':') != colon || colon == 0 || colon + 1 == authority.size()) return false;
            host = authority.substr(0, colon);
            port = authority.substr(colon + 1);
        } else {
            host = authority;
        }
    }
    if (!std::all_of(host.begin(), host.end(), [](unsigned char ch) {
            return std::isalnum(ch) != 0 || ch == '.' || ch == '-' || ch == ':';
        })) return false;
    unsigned long numericPort = 0;
    if (host.empty() || port.empty() ||
        !std::all_of(port.begin(), port.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
        return false;
    }
    try {
        numericPort = std::stoul(port);
    } catch (const std::exception&) {
        return false;
    }
    if (numericPort == 0 || numericPort > 65535) return false;

    if (pathStart == std::string::npos || target[pathStart] == '#') {
        path = "/";
    } else if (target[pathStart] == '?') {
        path = "/" + target.substr(pathStart);
    } else {
        path = target.substr(pathStart);
    }
    const size_t fragment = path.find('#');
    if (fragment != std::string::npos) path.resize(fragment);
    if (path.empty()) path = "/";
    return true;
}

std::string headerWithout(const std::string& headers, const std::set<std::string>& removed) {
    std::istringstream lines(headers);
    std::string line;
    std::ostringstream result;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if (colon != std::string::npos &&
            removed.count(lower(line.substr(0, colon))) != 0) continue;
        if (!line.empty()) result << line << "\r\n";
    }
    return result.str();
}

bool queryResponseBody(HINTERNET request, std::string& body) {
    std::array<char, 16 * 1024> buffer{};
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) return false;
        if (available == 0) return true;
        while (available) {
            DWORD received = 0;
            const DWORD requested = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
            if (!WinHttpReadData(request, buffer.data(), requested, &received)) return false;
            if (received == 0) return true;
            if (body.size() + received > kMaxResponseBodyBytes) return false;
            body.append(buffer.data(), received);
            available -= received;
        }
    }
}

std::string rawResponseHeaders(HINTERNET request) {
    DWORD bytes = 0;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                        WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes,
                        WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0) return {};
    std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 1);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                             WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &bytes,
                             WINHTTP_NO_HEADER_INDEX)) return {};
    const int utf8Size = WideCharToMultiByte(CP_UTF8, 0, buffer.data(), -1, nullptr, 0, nullptr, nullptr);
    if (utf8Size <= 1) return {};
    std::string result(static_cast<size_t>(utf8Size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buffer.data(), -1, result.data(), utf8Size, nullptr, nullptr);
    result.pop_back();
    return result;
}

bool upstreamRequest(const ParsedRequest& incoming, const Configuration& configuration,
                     std::string& response, std::string& error) {
    const size_t queryStart = incoming.target.find('?');
    const std::string path = incoming.target.empty() ? "/" :
        incoming.target.substr(0, queryStart);
    const std::string query = queryStart == std::string::npos ? "" : incoming.target.substr(queryStart);
    const std::wstring wideMethod = utf8Wide(incoming.method);
    const std::wstring widePath = utf8Wide(path + query);
    if (wideMethod.empty() || widePath.empty()) {
        error = "The intercepted asset request contains an invalid HTTP path.";
        return false;
    }

    HINTERNET session = WinHttpOpen(L"Y4hrware Asset Proxy/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        error = "Windows could not initialize the verified upstream HTTPS connection.";
        return false;
    }
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 15000);
    HINTERNET connection = WinHttpConnect(session, L"assetdelivery.roblox.com",
                                           INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(
        connection, wideMethod.c_str(), widePath.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    bool ok = request != nullptr;
    if (ok) {
        const DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
        WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION,
                         const_cast<DWORD*>(&decompression), sizeof(decompression));
        std::istringstream lines(incoming.headers);
        std::string line;
        const std::set<std::string> omitted{
            "host", "connection", "proxy-connection", "proxy-authorization",
            "proxy-authenticate", "content-length", "transfer-encoding", "accept-encoding"
        };
        while (std::getline(lines, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t colon = line.find(':');
            if (colon == std::string::npos || omitted.count(lower(line.substr(0, colon)))) continue;
            line += "\r\n";
            const std::wstring wideHeader = utf8Wide(line);
            if (wideHeader.empty() ||
                !WinHttpAddRequestHeaders(request, wideHeader.c_str(),
                    static_cast<DWORD>(wideHeader.size()), WINHTTP_ADDREQ_FLAG_ADD)) {
                ok = false;
                break;
            }
        }
    }
    if (ok) {
        const std::wstring identity = L"Accept-Encoding: identity\r\n";
        WinHttpAddRequestHeaders(request, identity.c_str(),
            static_cast<DWORD>(identity.size()), WINHTTP_ADDREQ_FLAG_ADD);
        ok = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            incoming.body.empty() ? WINHTTP_NO_REQUEST_DATA :
                const_cast<char*>(incoming.body.data()),
            static_cast<DWORD>(incoming.body.size()),
            static_cast<DWORD>(incoming.body.size()), 0) &&
            WinHttpReceiveResponse(request, nullptr);
    }
    std::string body;
    std::string responseHeaders;
    if (ok) {
        responseHeaders = rawResponseHeaders(request);
        ok = !responseHeaders.empty() && queryResponseBody(request, body);
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (!ok) {
        error = "The verified upstream asset request failed (Windows error " +
                std::to_string(GetLastError()) + ").";
        return false;
    }

    const size_t firstLineEnd = responseHeaders.find("\r\n");
    if (firstLineEnd == std::string::npos) {
        error = "The upstream asset service returned an invalid HTTP response.";
        return false;
    }
    const bool batch = incoming.method == "POST" &&
        path.rfind("/v1/assets/batch", 0) == 0;
    if (batch) {
        try {
            const json input = json::parse(incoming.body);
            json output = json::parse(body);
            RequestAssets requests;
            collectRequestAssets(input, requests);
            size_t replacements = 0;
            rewriteAssetLocations(output, requests, replacementMap(configuration), replacements);
            if (replacements) body = output.dump();
        } catch (const std::exception&) {
            // Pass through an unrecognized Roblox response unchanged.
        }
    }
    response = responseHeaders.substr(0, firstLineEnd + 2);
    const std::string retained = headerWithout(
        responseHeaders.substr(firstLineEnd + 2),
        {"connection", "content-length", "transfer-encoding", "content-encoding"});
    response += retained;
    response += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    response += "Connection: close\r\n\r\n";
    response += body;
    return true;
}

std::string errorResponse(int status, const char* reason) {
    const std::string body = std::string(reason) + "\n";
    return "HTTP/1.1 " + std::to_string(status) + " " + reason +
        "\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: " +
        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

std::string assetResponse(const Configuration& configuration, const std::string& path) {
    constexpr std::string_view prefix = "/__y4hrware/asset/";
    if (path.compare(0, prefix.size(), prefix) != 0) return {};
    std::string assetId = path.substr(prefix.size());
    const size_t query = assetId.find('?');
    if (query != std::string::npos) assetId.resize(query);
    if (assetId.empty() || !std::all_of(assetId.begin(), assetId.end(),
        [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
        return errorResponse(400, "Bad Request");
    }
    const auto replacements = replacementMap(configuration);
    const auto found = replacements.find(assetId);
    if (found == replacements.end() ||
        (found->second.assetTypeId != 0 &&
         !isSupportedAssetType(found->second.assetTypeId))) {
        return errorResponse(404, "Not Found");
    }
    if (found->second.file.empty()) {
        return "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
               "Content-Length: 0\r\nCache-Control: no-store\r\n"
               "Connection: close\r\n\r\n";
    }
    std::error_code filesystemError;
    const auto size = std::filesystem::file_size(found->second.file, filesystemError);
    if (filesystemError || size == 0 || size > kMaxResponseBodyBytes) {
        return errorResponse(404, "Not Found");
    }
    std::ifstream input(found->second.file, std::ios::binary);
    if (!input) return errorResponse(404, "Not Found");
    std::string body(static_cast<size_t>(size), '\0');
    if (!input.read(body.data(), static_cast<std::streamsize>(body.size()))) {
        return errorResponse(500, "Replacement Read Failed");
    }
    return "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: " +
        std::to_string(body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + body;
}

std::pair<std::string, std::string> splitAuthority(const std::string& authority) {
    const size_t colon = authority.rfind(':');
    if (colon == std::string::npos) return {authority, "443"};
    return {authority.substr(0, colon), authority.substr(colon + 1)};
}

}

ProxyServer::ProxyServer(std::filesystem::path directory) : directory_(std::move(directory)) {}

ProxyServer::~ProxyServer() {
    stop();
    EVP_PKEY_free(caKey_);
    X509_free(caCertificate_);
}

bool ProxyServer::start(const Configuration& configuration, std::string& error) {
    if (listener_ != INVALID_SOCKET) return true;
    if (!loadOrCreateCertificateAuthority(directory_, &caKey_, &caCertificate_, error)) return false;
    configuration_ = configuration;
    stopping_.store(false);
    listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener_ == INVALID_SOCKET) {
        error = "Could not create the local asset proxy socket (Windows error " +
                std::to_string(WSAGetLastError()) + ").";
        return false;
    }
    BOOL reuse = TRUE;
    setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (::bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
        ::listen(listener_, SOMAXCONN) == SOCKET_ERROR) {
        error = "Could not bind the local asset proxy to loopback (Windows error " +
                std::to_string(WSAGetLastError()) + ").";
        closesocket(listener_);
        listener_ = INVALID_SOCKET;
        return false;
    }
    int addressLength = sizeof(address);
    if (getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &addressLength) == SOCKET_ERROR) {
        error = "Could not determine the local asset proxy port.";
        closesocket(listener_);
        listener_ = INVALID_SOCKET;
        return false;
    }
    port_ = ntohs(address.sin_port);
    try {
        for (int i = 0; i < 8; ++i) {
            connectionWorkers_.emplace_back(&ProxyServer::connectionWorker, this);
        }
        acceptThread_ = std::thread(&ProxyServer::acceptConnections, this);
    } catch (const std::exception& exception) {
        error = std::string("Could not start local asset proxy workers: ") + exception.what();
        stop();
        return false;
    }
    return true;
}

void ProxyServer::stop() {
    if (listener_ == INVALID_SOCKET && connectionWorkers_.empty()) return;
    stopping_.store(true);
    if (listener_ != INVALID_SOCKET) {
        shutdown(listener_, SD_BOTH);
        closesocket(listener_);
        listener_ = INVALID_SOCKET;
    }
    {
        std::lock_guard<std::mutex> lock(activeMutex_);
        for (SOCKET connection : activeConnections_) shutdown(connection, SD_BOTH);
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        while (!pendingConnections_.empty()) {
            closesocket(pendingConnections_.front());
            pendingConnections_.pop();
        }
    }
    queueChanged_.notify_all();
    if (acceptThread_.joinable()) acceptThread_.join();
    for (auto& worker : connectionWorkers_) {
        if (worker.joinable()) worker.join();
    }
    connectionWorkers_.clear();
    port_ = 0;
}

void ProxyServer::updateConfiguration(const Configuration& configuration) {
    std::lock_guard<std::mutex> lock(configurationMutex_);
    configuration_ = configuration;
}

unsigned short ProxyServer::port() const {
    return port_;
}

std::string ProxyServer::caCertificatePem() const {
    return certificatePem(caCertificate_);
}

void ProxyServer::acceptConnections() {
    while (!stopping_.load()) {
        sockaddr_storage remote{};
        int remoteLength = sizeof(remote);
        SOCKET client = accept(listener_, reinterpret_cast<sockaddr*>(&remote), &remoteLength);
        if (client == INVALID_SOCKET) {
            if (stopping_.load()) break;
            continue;
        }
        DWORD timeout = 15000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO,
                   reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        {
            std::lock_guard<std::mutex> lock(activeMutex_);
            activeConnections_.insert(client);
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (pendingConnections_.size() >= 64) {
                closesocket(client);
                std::lock_guard<std::mutex> activeLock(activeMutex_);
                activeConnections_.erase(client);
                continue;
            }
            pendingConnections_.push(client);
        }
        queueChanged_.notify_one();
    }
}

void ProxyServer::connectionWorker() {
    for (;;) {
        SOCKET client = INVALID_SOCKET;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueChanged_.wait(lock, [&] {
                return stopping_.load() || !pendingConnections_.empty();
            });
            if (pendingConnections_.empty()) {
                if (stopping_.load()) return;
                continue;
            }
            client = pendingConnections_.front();
            pendingConnections_.pop();
        }
        try {
            handleConnection(client);
        } catch (const std::exception& error) {
            std::ofstream log(directory_ / L"worker.log", std::ios::binary | std::ios::app);
            const std::string message = std::string("Y4hrware asset proxy request failed: ") +
                error.what();
            if (log) log << message << "\n";
            else OutputDebugStringA((message + "\n").c_str());
        } catch (...) {
            std::ofstream log(directory_ / L"worker.log", std::ios::binary | std::ios::app);
            constexpr char message[] = "Y4hrware asset proxy request failed with an unknown error.";
            if (log) log << message << "\n";
            else OutputDebugStringA("Y4hrware asset proxy request failed with an unknown error.\n");
        }
        shutdown(client, SD_BOTH);
        closesocket(client);
        std::lock_guard<std::mutex> lock(activeMutex_);
        activeConnections_.erase(client);
    }
}

void ProxyServer::handleConnection(SOCKET client) {
    std::string header;
    if (!readSocketHeader(client, header)) return;
    const size_t end = header.find("\r\n\r\n");
    const size_t lineEnd = header.find("\r\n");
    if (lineEnd == std::string::npos) return;
    std::istringstream line(header.substr(0, lineEnd));
    std::string method, target, version;
    if (!(line >> method >> target >> version)) return;
    if (method != "CONNECT") {
        std::string host, port, path;
        if (!parseHttpProxyTarget(target, host, port, path)) {
            const std::string failure = errorResponse(400, "Invalid HTTP Proxy Request");
            sendSocket(client, failure.data(), failure.size());
            return;
        }
        SOCKET upstream = connectRemote(host, port);
        if (upstream == INVALID_SOCKET) {
            const std::string failure = errorResponse(502, "Upstream Connection Failed");
            sendSocket(client, failure.data(), failure.size());
            return;
        }
        const std::string headers = headerWithout(
            header.substr(lineEnd + 2, end - lineEnd - 2),
            {"connection", "proxy-connection", "proxy-authorization", "host"});
        std::string forwarded = method + " " + path + " " + version + "\r\n";
        const std::string hostHeader = host.find(':') == std::string::npos
            ? host : "[" + host + "]";
        forwarded += "Host: " + hostHeader + (port == "80" ? "" : ":" + port) + "\r\n";
        forwarded += headers;
        forwarded += "Connection: close\r\n\r\n";
        if (sendSocket(upstream, forwarded.data(), forwarded.size())) {
            relaySockets(client, upstream);
        }
        shutdown(upstream, SD_BOTH);
        closesocket(upstream);
        return;
    }
    auto [host, port] = splitAuthority(target);
    host = lower(host);
    if (host.empty() || port.empty()) return;
    if (host != kAssetHost || port != "443") {
        SOCKET upstream = connectRemote(host, port);
        if (upstream == INVALID_SOCKET) {
            const std::string failure = errorResponse(502, "Upstream Connection Failed");
            sendSocket(client, failure.data(), failure.size());
            return;
        }
        static constexpr char established[] = "HTTP/1.1 200 Connection established\r\n\r\n";
        if (sendSocket(client, established, sizeof(established) - 1)) relaySockets(client, upstream);
        shutdown(upstream, SD_BOTH);
        closesocket(upstream);
        return;
    }

    static constexpr char established[] = "HTTP/1.1 200 Connection established\r\n\r\n";
    if (!sendSocket(client, established, sizeof(established) - 1)) return;
    SSL_CTX* context = leafContext(host).get();
    if (!context) return;
    SSL* ssl = SSL_new(context);
    if (!ssl) return;
    SSL_set_fd(ssl, static_cast<int>(client));
    if (SSL_accept(ssl) != 1) {
        SSL_free(ssl);
        return;
    }
    std::string requestBytes;
    if (readSslRequest(ssl, requestBytes)) {
        ParsedRequest request;
        if (parseRequest(requestBytes, request)) {
            Configuration configuration;
            {
                std::lock_guard<std::mutex> lock(configurationMutex_);
                configuration = configuration_;
            }
            std::string response;
            if (request.target.rfind("/__y4hrware/asset/", 0) == 0) {
                response = assetResponse(configuration, request.target);
            } else {
                std::string error;
                if (!upstreamRequest(request, configuration, response, error)) {
                    response = errorResponse(502, "Asset Service Unavailable");
                }
            }
            writeSsl(ssl, response);
        }
    }
    SSL_shutdown(ssl);
    SSL_free(ssl);
}

std::shared_ptr<SSL_CTX> ProxyServer::leafContext(const std::string& hostname) {
    std::lock_guard<std::mutex> lock(contextsMutex_);
    const auto cached = leafContexts_.find(hostname);
    if (cached != leafContexts_.end()) return cached->second;

    EVP_PKEY* key = generateRsaKey(2048);
    X509* certificate = X509_new();
    if (!key || !certificate) {
        EVP_PKEY_free(key);
        X509_free(certificate);
        return {};
    }
    X509_NAME* subject = X509_get_subject_name(certificate);
    const bool certificateOk =
        X509_set_version(certificate, 2) == 1 &&
        ASN1_INTEGER_set(X509_get_serialNumber(certificate),
                        static_cast<long>(GetTickCount64() & 0x7fffffff)) == 1 &&
        X509_gmtime_adj(X509_getm_notBefore(certificate), -60) != nullptr &&
        X509_gmtime_adj(X509_getm_notAfter(certificate), 365L * 24 * 60 * 60) != nullptr &&
        X509_set_pubkey(certificate, key) == 1 &&
        X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
            reinterpret_cast<const unsigned char*>(hostname.c_str()), -1, -1, 0) == 1 &&
        X509_set_issuer_name(certificate, X509_get_subject_name(caCertificate_)) == 1 &&
        addCertificateExtension(certificate, caCertificate_, NID_basic_constraints,
                                "critical,CA:FALSE") &&
        addCertificateExtension(certificate, caCertificate_, NID_key_usage,
                                "critical,digitalSignature,keyEncipherment") &&
        addCertificateExtension(certificate, caCertificate_, NID_ext_key_usage, "serverAuth") &&
        addCertificateExtension(certificate, caCertificate_, NID_subject_alt_name,
                                ("DNS:" + hostname).c_str()) &&
        X509_sign(certificate, caKey_, EVP_sha256()) > 0;
    if (!certificateOk) {
        EVP_PKEY_free(key);
        X509_free(certificate);
        return {};
    }
    auto context = std::shared_ptr<SSL_CTX>(SSL_CTX_new(TLS_server_method()), SSL_CTX_free);
    const bool contextOk = context &&
        SSL_CTX_set_min_proto_version(context.get(), TLS1_2_VERSION) == 1 &&
        SSL_CTX_use_certificate(context.get(), certificate) == 1 &&
        SSL_CTX_use_PrivateKey(context.get(), key) == 1 &&
        SSL_CTX_check_private_key(context.get()) == 1;
    EVP_PKEY_free(key);
    X509_free(certificate);
    if (!contextOk) return {};
    leafContexts_.emplace(hostname, context);
    return context;
}

}

#endif
