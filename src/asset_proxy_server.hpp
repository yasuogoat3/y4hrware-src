#pragma once

#include "asset_proxy.hpp"

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <queue>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#include <winsock2.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

namespace y4hr::assets {

class ProxyServer {
public:
    explicit ProxyServer(std::filesystem::path directory);
    ~ProxyServer();

    ProxyServer(const ProxyServer&) = delete;
    ProxyServer& operator=(const ProxyServer&) = delete;

    bool start(const Configuration& configuration, std::string& error);
    void stop();
    void updateConfiguration(const Configuration& configuration);
    unsigned short port() const;
    std::string caCertificatePem() const;

private:
    void acceptConnections();
    void connectionWorker();
    void handleConnection(SOCKET client);
    std::shared_ptr<SSL_CTX> leafContext(const std::string& hostname);

    std::filesystem::path directory_;
    EVP_PKEY* caKey_ = nullptr;
    X509* caCertificate_ = nullptr;
    std::atomic<SOCKET> listener_{INVALID_SOCKET};
    std::atomic<bool> stopping_{false};
    std::thread acceptThread_;
    std::mutex queueMutex_;
    std::condition_variable queueChanged_;
    std::queue<SOCKET> pendingConnections_;
    std::vector<std::thread> connectionWorkers_;
    std::mutex activeMutex_;
    std::set<SOCKET> activeConnections_;
    mutable std::mutex configurationMutex_;
    Configuration configuration_;
    std::mutex contextsMutex_;
    std::unordered_map<std::string, std::shared_ptr<SSL_CTX>> leafContexts_;
    unsigned short port_ = 0;
};

}
#endif
