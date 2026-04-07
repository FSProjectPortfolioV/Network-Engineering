#pragma once
#include <iostream>
#include <vector>
#include <string>
#include <unordered_map>
#include <thread>
#include <atomic>

#include <winsock2.h>
#include <ws2tcpip.h>

#pragma comment (lib, "Ws2_32.lib")

class TCPServer {
public:
    TCPServer();
    ~TCPServer();

    bool Initialize(int port, int capacity, char commandChar);
    void Update();
    void Shutdown();

private:
    // --- Core TCP ---
    SOCKET listenSocket;
    std::vector<SOCKET> clientSockets;
    fd_set masterSet;

    int maxCapacity;
    char cmdChar;

    // Phase III needs TCP port value for broadcast message
    int tcpPort = 0;

    // --- Phase II State ---
    std::unordered_map<std::string, std::string> registeredUsers; // username -> password
    std::unordered_map<SOCKET, std::string> authedClients;        // socket -> username

    std::string logFilePath = "server.log";

    // --- Phase III UDP Broadcast ---
    std::thread udpThread;
    std::atomic<bool> udpRunning{ false };

    void UDPBroadcastLoop(unsigned short udpPort, int intervalSeconds);

    // --- Helpers ---
    void DisplayServerIPs();
    void HandleNewConnection();
    void HandleClientMessage(SOCKET clientSocket);
    void RemoveClient(SOCKET clientSocket);

    // --- Command Handling ---
    void SendWelcome(SOCKET clientSocket);
    void SendHelp(SOCKET clientSocket);
    void HandleCommand(SOCKET clientSocket, const std::string& msg);
    void RelayGlobal(SOCKET from, const std::string& text);
    void RelayDM(SOCKET from, const std::string& toUser, const std::string& text);

    bool IsAuthenticated(SOCKET clientSocket) const;
    std::string GetUsername(SOCKET clientSocket) const;

    SOCKET FindSocketByUsername(const std::string& user) const;

    // --- Logging ---
    void LogLine(const std::string& line);
    void Cmd_GetLog(SOCKET clientSocket, int lastN = 50);

    // --- Framing & IO Helpers ---
    bool SendData(SOCKET sock, const std::string& message);
    bool RecvData(SOCKET sock, std::vector<char>& buffer);

    // --- Utilities ---
    static std::string Trim(const std::string& s);
    static std::vector<std::string> SplitWS(const std::string& s);
    static std::string NowTimestamp();

    // For UDP broadcast message
    static std::string GetPrimaryIPv4String();
};
