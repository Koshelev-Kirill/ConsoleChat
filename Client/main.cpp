
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <atomic>
#include <deque>
#include <mutex>

#pragma comment(lib, "Ws2_32.lib")

std::atomic<bool> running(true);

std::string username;
std::string serverIp = "127.0.0.1";
int serverPort = 54000;
int visibleMessages = 20;
std::deque<std::string> messageHistory;
std::mutex historyMutex;

bool loadClientConfig()
{
    std::ifstream file("client_config.txt");

    if (!file.is_open())
    {
        std::cout << "Cannot open client_config.txt\n";
        return false;
    }

    std::string line;

    while (std::getline(file, line))
    {
        size_t separator = line.find('=');

        if (separator == std::string::npos)
            continue;

        std::string key = line.substr(0, separator);
        std::string value = line.substr(separator + 1);

        if (key == "username")
            username = value;
        else if (key == "server_ip")
            serverIp = value;
        else if (key == "server_port")
            serverPort = std::stoi(value);
        else if (key == "visible_messages")
            visibleMessages = std::stoi(value);
    }

    if (username.empty() ||
        serverPort < 1 || serverPort > 65535 ||
        visibleMessages < 1)
    {
        std::cout << "Invalid client configuration\n";
        return false;
    }

    return true;
}

bool sendAll(SOCKET socket, const std::string& data)
{
    size_t totalSent = 0;

    while (totalSent < data.size())
    {
        int sent = send(
            socket,
            data.c_str() + totalSent,
            static_cast<int>(data.size() - totalSent),
            0
        );

        if (sent <= 0)
            return false;

        totalSent += sent;
    }

    return true;
}

bool receiveLine(SOCKET socket, std::string& line)
{
    line.clear();
    char ch;

    while (true)
    {
        int received = recv(socket, &ch, 1, 0);

        if (received <= 0)
            return false;

        if (ch == '\n')
            return true;

        if (ch != '\r')
            line += ch;

        if (line.size() > 1024)
            return false;
    }
}

void receiveMessages(SOCKET socket)
{
    std::string message;

    while (running)
    {
        if (!receiveLine(socket, message))
            break;

        std::cout << "\n" << message << "\n";
        std::cout << "Enter message: ";
    }

    running = false;
}

int main()
{
    if (!loadClientConfig())
        return 1;

    std::cout << "Username: " << username << '\n';
    std::cout << "Server: " << serverIp
        << ":" << serverPort << '\n';

    WSADATA wsaData;

    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
    {
        std::cout << "WSAStartup failed\n";
        return 1;
    }

    SOCKET clientSocket = socket(
        AF_INET,
        SOCK_STREAM,
        IPPROTO_TCP
    );

    if (clientSocket == INVALID_SOCKET)
    {
        std::cout << "Socket creation failed\n";
        WSACleanup();
        return 1;
    }

    sockaddr_in serverAddress{};
    serverAddress.sin_family = AF_INET;
    serverAddress.sin_port = htons(
        static_cast<u_short>(serverPort)
    );

    if (InetPtonA(
        AF_INET,
        serverIp.c_str(),
        &serverAddress.sin_addr
    ) != 1)
    {
        std::cout << "Invalid server IP address\n";
        closesocket(clientSocket);
        WSACleanup();
        return 1;
    }

    if (connect(
        clientSocket,
        (sockaddr*)&serverAddress,
        sizeof(serverAddress)
    ) == SOCKET_ERROR)
    {
        std::cout << "Connection failed\n";
        closesocket(clientSocket);
        WSACleanup();
        return 1;
    }

    std::cout << "Connected to server!\n";

    std::string password;

    std::cout << "Password: ";
    std::getline(std::cin, password);

    // Отправляем логин и пароль
    if (!sendAll(clientSocket, username + "\n" + password + "\n"))
    {
        std::cout << "Authentication request failed\n";
        closesocket(clientSocket);
        WSACleanup();
        return 1;
    }

    // Ждём ответ сервера
    std::string response;

    if (!receiveLine(clientSocket, response))
    {
        std::cout << "Server disconnected\n";
        closesocket(clientSocket);
        WSACleanup();
        return 1;
    }

    if (response != "AUTH_OK")
    {
        std::cout << "Authorization failed. Check username and password.\n";
        closesocket(clientSocket);
        WSACleanup();
        return 1;
    }

    std::cout << "Authorization successful!\n";
    std::cout << "Type exit to leave the chat.\n";

    std::thread receiver(receiveMessages, clientSocket);

    while (running)
    {
        std::string message;

        std::cout << "Enter message: ";

        if (!std::getline(std::cin, message))
            break;

        if (message == "exit")
            break;

        if (!sendAll(clientSocket, message + "\n"))
        {
            std::cout << "Sending failed\n";
            break;
        }
    }

    running = false;

    shutdown(clientSocket, SD_BOTH);

    if (receiver.joinable())
        receiver.join();

    closesocket(clientSocket);
    WSACleanup();

    std::cout << "Disconnected\n";

    return 0;
}
