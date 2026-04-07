#include "TCPServer.h"

#include <fstream>
#include <sstream>
#include <chrono>
#include <ctime>
#include <algorithm>

// ----------------- Ctor/Dtor -----------------

TCPServer::TCPServer()
    : listenSocket(INVALID_SOCKET), maxCapacity(0), cmdChar('/')
{
    FD_ZERO(&masterSet);
}

TCPServer::~TCPServer() {
    Shutdown();
}

// ----------------- Initialize / Shutdown -----------------

bool TCPServer::Initialize(int port, int capacity, char commandChar) {
    maxCapacity = capacity;
    cmdChar = commandChar;
    tcpPort = port;

    // 1) Winsock
    WSADATA wsaData;
    int result = WSAStartup(MAKEWORD(2, 2), &wsaData);
    if (result != 0) {
        std::cerr << "WSAStartup failed: " << result << "\n";
        return false;
    }

    // 2) Resolve bind address
    addrinfo* addrResult = nullptr;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;

    std::string portStr = std::to_string(port);
    result = getaddrinfo(nullptr, portStr.c_str(), &hints, &addrResult);
    if (result != 0) {
        std::cerr << "getaddrinfo failed: " << result << "\n";
        WSACleanup();
        return false;
    }

    // 3) Create listen socket
    listenSocket = socket(addrResult->ai_family, addrResult->ai_socktype, addrResult->ai_protocol);
    if (listenSocket == INVALID_SOCKET) {
        std::cerr << "socket() failed: " << WSAGetLastError() << "\n";
        freeaddrinfo(addrResult);
        WSACleanup();
        return false;
    }

    // 4) Bind
    result = bind(listenSocket, addrResult->ai_addr, (int)addrResult->ai_addrlen);
    freeaddrinfo(addrResult);

    if (result == SOCKET_ERROR) {
        std::cerr << "bind failed: " << WSAGetLastError() << "\n";
        closesocket(listenSocket);
        listenSocket = INVALID_SOCKET;
        WSACleanup();
        return false;
    }

    // 5) Listen
    if (listen(listenSocket, SOMAXCONN) == SOCKET_ERROR) {
        std::cerr << "listen failed: " << WSAGetLastError() << "\n";
        closesocket(listenSocket);
        listenSocket = INVALID_SOCKET;
        WSACleanup();
        return false;
    }

    FD_SET(listenSocket, &masterSet);

    std::cout << "Server Initialized on Port " << port << "\n";
    DisplayServerIPs();

    LogLine("SERVER START");

    // -------- Phase III: Start UDP broadcaster thread ----------
    // Pick a UDP broadcast port you will filter in Wireshark
    constexpr unsigned short UDP_PORT = 6000;
    constexpr int INTERVAL_SECONDS = 3;

    udpRunning = true;
    udpThread = std::thread(&TCPServer::UDPBroadcastLoop, this, UDP_PORT, INTERVAL_SECONDS);

    return true;
}

void TCPServer::Shutdown() {
    // Stop UDP thread first
    if (udpRunning) {
        udpRunning = false;
        if (udpThread.joinable()) udpThread.join();
    }

    // Close clients
    for (SOCKET s : clientSockets) {
        closesocket(s);
    }
    clientSockets.clear();

    // Close listener
    if (listenSocket != INVALID_SOCKET) {
        closesocket(listenSocket);
        listenSocket = INVALID_SOCKET;
    }

    FD_ZERO(&masterSet);

    WSACleanup();
}

// ----------------- Update Loop -----------------

void TCPServer::Update() {
    fd_set readSet = masterSet;

    timeval timeout{};
    timeout.tv_sec = 0;
    timeout.tv_usec = 10000;

    int socketCount = select(0, &readSet, nullptr, nullptr, &timeout);
    if (socketCount == SOCKET_ERROR) {
        std::cerr << "select error: " << WSAGetLastError() << "\n";
        return;
    }

    if (FD_ISSET(listenSocket, &readSet)) {
        HandleNewConnection();
    }

    // Iterate backwards so RemoveClient won't skip sockets
    for (int i = (int)clientSockets.size() - 1; i >= 0; --i) {
        SOCKET s = clientSockets[i];
        if (FD_ISSET(s, &readSet)) {
            HandleClientMessage(s);
        }
    }
}

// ----------------- Connections -----------------

void TCPServer::HandleNewConnection() {
    SOCKET clientSocket = accept(listenSocket, nullptr, nullptr);
    if (clientSocket == INVALID_SOCKET) {
        std::cerr << "accept failed: " << WSAGetLastError() << "\n";
        return;
    }

    if ((int)clientSockets.size() >= maxCapacity) {
        SendData(clientSocket, "Server Full. Disconnecting.");
        closesocket(clientSocket);
        return;
    }

    FD_SET(clientSocket, &masterSet);
    clientSockets.push_back(clientSocket);

    std::cout << "Client connected. Total: " << clientSockets.size() << "/" << maxCapacity << "\n";
    LogLine("CONNECT: socket=" + std::to_string((int)clientSocket));

    SendWelcome(clientSocket);
}

void TCPServer::HandleClientMessage(SOCKET clientSocket) {
    std::vector<char> buffer;
    if (!RecvData(clientSocket, buffer)) {
        RemoveClient(clientSocket);
        return;
    }

    std::string msg(buffer.begin(), buffer.end());
    msg = Trim(msg);

    if (msg.empty()) return;

    // Commands must start with cmdChar
    if (!msg.empty() && msg[0] == cmdChar) {
        HandleCommand(clientSocket, msg);
        return;
    }

    // Plain text chat allowed only if authenticated
    if (!IsAuthenticated(clientSocket)) {
        SendData(clientSocket, "ERROR: Not authenticated.");
        return;
    }

    RelayGlobal(clientSocket, msg);
}

void TCPServer::RemoveClient(SOCKET clientSocket) {
    // If authed, log logout/disconnect
    auto it = authedClients.find(clientSocket);
    if (it != authedClients.end()) {
        LogLine("LOGOUT(disconnect): " + it->second);
        authedClients.erase(it);
    }

    LogLine("DISCONNECT: socket=" + std::to_string((int)clientSocket));
    std::cout << "Client disconnected.\n";

    closesocket(clientSocket);
    FD_CLR(clientSocket, &masterSet);

    for (auto vit = clientSockets.begin(); vit != clientSockets.end(); ) {
        if (*vit == clientSocket) vit = clientSockets.erase(vit);
        else ++vit;
    }
}

// ----------------- Welcome / Help -----------------

void TCPServer::SendWelcome(SOCKET clientSocket) {
    std::ostringstream oss;
    oss << "Welcome to the server!\n";
    oss << "Commands start with '" << cmdChar << "'. Type " << cmdChar << "help for commands.\n";
    oss << "Phase II: Register/Login required for chat.";
    SendData(clientSocket, oss.str());
}

void TCPServer::SendHelp(SOCKET clientSocket) {
    std::string help =
        "Commands:\n"
        "/help\n"
        "/register <username> <password>\n"
        "/login <username> <password>\n"
        "/logout\n"
        "/getlist\n"
        "/getlog\n"
        "/msg <message>\n"
        "/dm <username> <message>";
    SendData(clientSocket, help);
}

// ----------------- Command Handling -----------------

void TCPServer::HandleCommand(SOCKET clientSocket, const std::string& msg) {
    // Strip leading cmdChar
    std::string body = msg.substr(1);
    body = Trim(body);
    if (body.empty()) {
        SendData(clientSocket, "ERROR: Empty command.");
        return;
    }

    auto parts = SplitWS(body);
    std::string cmd = parts[0];
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), ::tolower);

    if (cmd == "help") {
        SendHelp(clientSocket);
        return;
    }

    if (cmd == "register") {
        if (parts.size() < 3) {
            SendData(clientSocket, "ERROR: Usage: /register <username> <password>");
            return;
        }
        std::string user = parts[1];
        std::string pass = parts[2];

        if (registeredUsers.find(user) != registeredUsers.end()) {
            SendData(clientSocket, "ERROR: Username already registered.");
            return;
        }

        registeredUsers[user] = pass;
        LogLine("REGISTER: " + user);
        SendData(clientSocket, "REGISTER successful.");
        return;
    }

    if (cmd == "login") {
        if (parts.size() < 3) {
            SendData(clientSocket, "ERROR: Usage: /login <username> <password>");
            return;
        }
        std::string user = parts[1];
        std::string pass = parts[2];

        auto it = registeredUsers.find(user);
        if (it == registeredUsers.end() || it->second != pass) {
            SendData(clientSocket, "ERROR: Invalid credentials.");
            return;
        }

        authedClients[clientSocket] = user;
        LogLine("LOGIN: " + user);
        SendData(clientSocket, "LOGIN successful.");
        return;
    }

    if (cmd == "logout") {
        if (!IsAuthenticated(clientSocket)) {
            SendData(clientSocket, "ERROR: Not authenticated.");
            return;
        }
        std::string user = GetUsername(clientSocket);
        authedClients.erase(clientSocket);
        LogLine("LOGOUT: " + user);
        SendData(clientSocket, "LOGOUT successful.");
        return;
    }

    if (cmd == "getlist") {
        if (!IsAuthenticated(clientSocket)) {
            SendData(clientSocket, "ERROR: Not authenticated.");
            return;
        }

        std::ostringstream oss;
        oss << "Online users:\n";
        for (const auto& kv : authedClients) {
            oss << "- " << kv.second << "\n";
        }
        SendData(clientSocket, oss.str());
        return;
    }

    if (cmd == "getlog") {
        if (!IsAuthenticated(clientSocket)) {
            SendData(clientSocket, "ERROR: Not authenticated.");
            return;
        }
        Cmd_GetLog(clientSocket, 50);
        return;
    }

    if (cmd == "msg") {
        if (!IsAuthenticated(clientSocket)) {
            SendData(clientSocket, "ERROR: Not authenticated.");
            return;
        }
        if (parts.size() < 2) {
            SendData(clientSocket, "ERROR: Usage: /msg <message>");
            return;
        }
        // Rebuild message after "msg "
        size_t pos = body.find(' ');
        std::string text = (pos == std::string::npos) ? "" : Trim(body.substr(pos + 1));
        if (text.empty()) {
            SendData(clientSocket, "ERROR: Usage: /msg <message>");
            return;
        }
        RelayGlobal(clientSocket, text);
        return;
    }

    if (cmd == "dm") {
        if (!IsAuthenticated(clientSocket)) {
            SendData(clientSocket, "ERROR: Not authenticated.");
            return;
        }
        if (parts.size() < 3) {
            SendData(clientSocket, "ERROR: Usage: /dm <username> <message>");
            return;
        }

        std::string toUser = parts[1];
        // message starts after "/dm <user> "
        // body = "dm user message..."
        size_t firstSpace = body.find(' ');
        size_t secondSpace = (firstSpace == std::string::npos) ? std::string::npos : body.find(' ', firstSpace + 1);
        std::string text = (secondSpace == std::string::npos) ? "" : Trim(body.substr(secondSpace + 1));

        if (text.empty()) {
            SendData(clientSocket, "ERROR: Usage: /dm <username> <message>");
            return;
        }

        RelayDM(clientSocket, toUser, text);
        return;
    }

    SendData(clientSocket, "ERROR: Unknown command. Type /help.");
}

void TCPServer::RelayGlobal(SOCKET from, const std::string& text) {
    std::string fromUser = GetUsername(from);
    std::string out = "[" + fromUser + "]: " + text;

    LogLine("MSG: " + fromUser + " -> global : " + text);

    for (const auto& kv : authedClients) {
        SendData(kv.first, out);
    }
}

void TCPServer::RelayDM(SOCKET from, const std::string& toUser, const std::string& text) {
    SOCKET toSock = FindSocketByUsername(toUser);
    if (toSock == INVALID_SOCKET) {
        SendData(from, "ERROR: User not online.");
        return;
    }

    std::string fromUser = GetUsername(from);

    SendData(from, "[DM to " + toUser + "]: " + text);
    SendData(toSock, "[DM from " + fromUser + "]: " + text);

    LogLine("DM: " + fromUser + " -> " + toUser + " : " + text);
}

bool TCPServer::IsAuthenticated(SOCKET clientSocket) const {
    return authedClients.find(clientSocket) != authedClients.end();
}

std::string TCPServer::GetUsername(SOCKET clientSocket) const {
    auto it = authedClients.find(clientSocket);
    if (it == authedClients.end()) return "Unknown";
    return it->second;
}

SOCKET TCPServer::FindSocketByUsername(const std::string& user) const {
    for (const auto& kv : authedClients) {
        if (kv.second == user) return kv.first;
    }
    return INVALID_SOCKET;
}

// ----------------- Logging -----------------

void TCPServer::LogLine(const std::string& line) {
    std::ofstream out(logFilePath, std::ios::app);
    if (!out.is_open()) return;
    out << "[" << NowTimestamp() << "] " << line << "\n";
}

void TCPServer::Cmd_GetLog(SOCKET clientSocket, int lastN) {
    std::ifstream in(logFilePath);
    if (!in.is_open()) {
        SendData(clientSocket, "ERROR: Log file not available.");
        return;
    }

    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);

    int start = (int)lines.size() - lastN;
    if (start < 0) start = 0;

    // Header (small, safe)
    SendData(clientSocket, "Last " + std::to_string(lastN) + " log entries:");

    // Send line-by-line to stay under 255 bytes
    for (int i = start; i < (int)lines.size(); i++) {
        const std::string& L = lines[i];
        const size_t MAX_CHUNK = 240;

        if (L.size() <= MAX_CHUNK) {
            SendData(clientSocket, L);
        }
        else {
            size_t pos = 0;
            while (pos < L.size()) {
                size_t remaining = L.size() - pos;
                size_t n = (remaining < MAX_CHUNK) ? remaining : MAX_CHUNK;
                SendData(clientSocket, L.substr(pos, n));
                pos += n;
            }
        }
    }

    SendData(clientSocket, "-- end of log --");
}

// ----------------- Framing -----------------
// Protocol: [1 byte length] + [payload includes '\0']
// IMPORTANT: We include '\0' in the length to match SpaghettiRelay expectation.

bool TCPServer::SendData(SOCKET sock, const std::string& message) {
    // include null terminator in payload
    std::string payload = message;
    payload.push_back('\0');

    if (payload.size() > 255) {
        // too large for 1-byte header protocol
        return false;
    }

    std::vector<char> packet;
    packet.push_back((char)payload.size());
    packet.insert(packet.end(), payload.begin(), payload.end());

    int total = (int)packet.size();
    int sent = 0;

    while (sent < total) {
        int r = send(sock, packet.data() + sent, total - sent, 0);
        if (r == SOCKET_ERROR) {
            return false;
        }
        sent += r;
    }
    return true;
}

bool TCPServer::RecvData(SOCKET sock, std::vector<char>& buffer) {
    char lenBuf[1];
    int bytesRead = recv(sock, lenBuf, 1, 0);
    if (bytesRead <= 0) return false;

    int msgLen = (unsigned char)lenBuf[0];
    if (msgLen <= 0) return false;

    buffer.resize(msgLen);

    int received = 0;
    while (received < msgLen) {
        int r = recv(sock, buffer.data() + received, msgLen - received, 0);
        if (r <= 0) return false;
        received += r;
    }

    // buffer includes '\0' at end; strip it for internal string handling
    if (!buffer.empty() && buffer.back() == '\0') {
        buffer.pop_back();
    }
    return true;
}

// ----------------- Utilities -----------------

std::string TCPServer::Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace((unsigned char)s[a])) a++;
    size_t b = s.size();
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::vector<std::string> TCPServer::SplitWS(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream iss(s);
    std::string w;
    while (iss >> w) out.push_back(w);
    return out;
}

std::string TCPServer::NowTimestamp() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    tm = *std::localtime(&t);
#endif
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    return std::string(buf);
}

// ----------------- Display IPs (Phase I) -----------------

void TCPServer::DisplayServerIPs() {
    std::cout << "--- Server IP Addresses ---\n";
    char hostname[256];
    if (gethostname(hostname, sizeof(hostname)) == 0) {
        addrinfo hints{}, * res = nullptr, * p = nullptr;
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;

        if (getaddrinfo(hostname, nullptr, &hints, &res) == 0) {
            for (p = res; p != nullptr; p = p->ai_next) {
                void* addr = nullptr;
                std::string ipVer;
                char ipstr[INET6_ADDRSTRLEN]{};

                if (p->ai_family == AF_INET) {
                    sockaddr_in* ipv4 = (sockaddr_in*)p->ai_addr;
                    addr = &(ipv4->sin_addr);
                    ipVer = "IPv4";
                }
                else if (p->ai_family == AF_INET6) {
                    sockaddr_in6* ipv6 = (sockaddr_in6*)p->ai_addr;
                    addr = &(ipv6->sin6_addr);
                    ipVer = "IPv6";
                }
                else {
                    continue;
                }

                inet_ntop(p->ai_family, addr, ipstr, sizeof(ipstr));
                std::cout << ipVer << ": " << ipstr << "\n";
            }
            freeaddrinfo(res);
        }
    }
    std::cout << "---------------------------\n";
}

std::string TCPServer::GetPrimaryIPv4String() {
    // Best-effort "primary" IPv4 for broadcast message
    char hostname[256];
    if (gethostname(hostname, sizeof(hostname)) != 0) {
        return "127.0.0.1";
    }

    addrinfo hints{}, * res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(hostname, nullptr, &hints, &res) != 0 || !res) {
        if (res) freeaddrinfo(res);
        return "127.0.0.1";
    }

    sockaddr_in* addr = (sockaddr_in*)res->ai_addr;
    char ipStr[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &(addr->sin_addr), ipStr, sizeof(ipStr));
    freeaddrinfo(res);

    if (ipStr[0] == '\0') return "127.0.0.1";
    return std::string(ipStr);
}

// ----------------- Phase III UDP Broadcast -----------------

void TCPServer::UDPBroadcastLoop(unsigned short udpPort, int intervalSeconds) {
    SOCKET udpSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udpSock == INVALID_SOCKET) {
        std::cerr << "[UDP] socket() failed: " << WSAGetLastError() << "\n";
        return;
    }

    BOOL enable = TRUE;
    int opt = setsockopt(udpSock, SOL_SOCKET, SO_BROADCAST, (char*)&enable, sizeof(enable));
    if (opt == SOCKET_ERROR) {
        std::cerr << "[UDP] setsockopt(SO_BROADCAST) failed: " << WSAGetLastError() << "\n";
        closesocket(udpSock);
        return;
    }

    sockaddr_in baddr{};
    baddr.sin_family = AF_INET;
    baddr.sin_port = htons(udpPort);
    baddr.sin_addr.s_addr = INADDR_BROADCAST; // 255.255.255.255

    std::string ip = GetPrimaryIPv4String();

    while (udpRunning) {
        std::string msg = ip + ":" + std::to_string(tcpPort);

        // Optional debug: you can remove this after confirming Wireshark sees it
        std::cout << "[UDP] Broadcasting: " << msg << " (udp:" << udpPort << ")\n";

        int r = sendto(
            udpSock,
            msg.c_str(),
            (int)msg.size(),
            0,
            (sockaddr*)&baddr,
            sizeof(baddr)
        );

        if (r == SOCKET_ERROR) {
            std::cerr << "[UDP] sendto failed: " << WSAGetLastError() << "\n";
        }

        std::this_thread::sleep_for(std::chrono::seconds(intervalSeconds));
    }

    closesocket(udpSock);
}
