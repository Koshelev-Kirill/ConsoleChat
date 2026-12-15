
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
#include <stdexcept>

#pragma comment(lib, "Ws2_32.lib")

std::atomic<bool> running(true);

std::string username;
std::string serverIp = "127.0.0.1";
int serverPort = 54000;
int visibleMessages = 20;
std::deque<std::string> messageHistory;
std::mutex historyMutex;
std::mutex coutMutex;

bool parseInt(const std::string& text, int& value)
{
    if (text.empty())
        return false;

    try
    {
        size_t processed = 0;
        int parsed = std::stoi(text, &processed);

        if (processed != text.size())
            return false;

        value = parsed;
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

bool loadClientConfig()
{
    const std::string configFile = "client_config.txt";
    std::ifstream file(configFile);

    if (!file.is_open())
    {
        std::cout << "Cannot open " << configFile << '\n';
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
        {
            if (!parseInt(value, serverPort) ||
                serverPort < 1 || serverPort > 65535)
            {
                std::cout << "Invalid parameter '" << key
                    << "' in " << configFile << '\n';
                return false;
            }
        }
        else if (key == "visible_messages")
        {
            if (!parseInt(value, visibleMessages) ||
                visibleMessages < 1)
            {
                std::cout << "Invalid parameter '" << key
                    << "' in " << configFile << '\n';
                return false;
            }
        }
    }

    if (username.empty())
    {
        std::cout << "Invalid parameter 'username' in "
            << configFile << '\n';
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

void addMessageToHistory(const std::string& message)
{
    std::lock_guard<std::mutex> lock(historyMutex);

    messageHistory.push_back(message);

    while (static_cast<int>(messageHistory.size()) > visibleMessages)
        messageHistory.pop_front();
}

void printMessageHistory()
{
    std::lock_guard<std::mutex> historyLock(historyMutex);
    std::lock_guard<std::mutex> coutLock(coutMutex);

    if (messageHistory.empty())
    {
        std::cout << "Message history is empty\n";
        return;
    }

    std::cout << "Last " << messageHistory.size()
        << " messages:\n";

    for (const std::string& item : messageHistory)
        std::cout << item << '\n';
}

void receiveMessages(SOCKET socket)
{
    std::string message;

    while (running)
    {
        if (!receiveLine(socket, message))
            break;

        if (message.empty())
            continue;

        if (message.rfind("ERROR: ", 0) != 0 &&
            message.rfind("Online users (", 0) != 0)
        {
            addMessageToHistory(message);
        }

        {
            std::lock_guard<std::mutex> lock(coutMutex);
            std::cout << "\n" << message << "\n";
            std::cout << "Enter message: " << std::flush;
        }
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
    std::cout << "Commands: /history, /who, exit\n";

    std::thread receiver(receiveMessages, clientSocket);

    while (running)
    {
        std::string message;

        {
            std::lock_guard<std::mutex> lock(coutMutex);
            std::cout << "Enter message: " << std::flush;
        }

        if (!std::getline(std::cin, message))
            break;

        if (message == "exit")
            break;

        if (message == "/history")
        {
            printMessageHistory();
            continue;
        }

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
