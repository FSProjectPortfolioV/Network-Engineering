#include <iostream>
#include <string>
#include <conio.h> // For _kbhit
#include "TCPServer.h"

int main() {
    int port;
    int capacity;
    char commandChar;

    // Prompt User for Server Info
    std::cout << "--- CNE Project Phase I Setup ---" << std::endl;
    std::cout << "Enter Server Port (e.g., 5000): ";
    std::cin >> port;
    std::cout << "Enter Chat Capacity (e.g., 5): ";
    std::cin >> capacity;
    std::cout << "Enter Command Character (e.g., /): ";
    std::cin >> commandChar;

    TCPServer server;
    if (!server.Initialize(port, capacity, commandChar)) {
        std::cout << "Failed to initialize server. Press Enter to exit.";
        std::cin.ignore();
        std::cin.get();
        return 1;
    }

    std::cout << "Server is running... Press ESC to stop." << std::endl;

    // Main Loop
    bool isRunning = true;
    while (isRunning) {
        // Run Server Logic
        server.Update();

        // Simple Input Check to exit
        if (_kbhit()) {
            char ch = _getch();
            if (ch == 27) { // ESC key
                isRunning = false;
            }
        }
    }

    server.Shutdown();
    std::cout << "Server shutdown." << std::endl;

    return 0;
}