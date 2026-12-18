
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <algorithm>
#include <fstream>
#include <unordered_map>
#include <stdexcept>

#pragma comment(lib, "Ws2_32.lib")

struct Client
{
    SOCKET socket;
    std::string username;
};

std::vector<Client> clients;
std::mutex clientsMutex;
std::mutex coutMutex;
std::mutex logMutex;

int serverPort = 54000;
std::string usersFile = "users.txt";
std::string logFile = "server.log";

std::unordered_map<std::string, std::string> users;


void logEvent(const std::string& event)
{
    std::lock_guard<std::mutex> lock(logMutex);

    // Получаем текущее время
    auto now = std::chrono::system_clock::now();
    std::time_t currentTime =
        std::chrono::system_clock::to_time_t(now);

    std::tm timeInfo{};
    localtime_s(&timeInfo, &currentTime);

    // Открываем файл в режиме добавления
    std::ofstream file(logFile, std::ios::app);

    if (!file.is_open())
    {
        std::cerr << "Cannot open log file: "
            << logFile << std::endl;
        return;
    }

    file << std::put_time(&timeInfo, "%Y-%m-%d %H:%M:%S")
        << " | " << event << '\n';
}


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


bool loadServerConfig()
{
    const std::string configFile = "server_config.txt";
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

        if (key == "port")
        {
            if (!parseInt(value, serverPort) ||
                serverPort < 1 || serverPort > 65535)
            {
                std::cout << "Invalid parameter '" << key
                    << "' in " << configFile << '\n';
                return false;
            }
        }
        else if (key == "users_file")
            usersFile = value;
        else if (key == "log_file")
            logFile = value;
    }

    return true;
}

// Отправка всех байтов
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

// Получение одной строки до \n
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


bool isValidMessage(const std::string& message)
{
    if (message.empty())
        return false;

    size_t i = 0;
    int characterCount = 0;

    while (i < message.size())
    {
        unsigned char c = static_cast<unsigned char>(message[i]);
        unsigned int codePoint = 0;
        size_t length = 0;

        // Определяем длину UTF-8 символа
        if (c <= 0x7F)
        {
            codePoint = c;
            length = 1;
        }
        else if ((c & 0xE0) == 0xC0)
        {
            codePoint = c & 0x1F;
            length = 2;
        }
        else if ((c & 0xF0) == 0xE0)
        {
            codePoint = c & 0x0F;
            length = 3;
        }
        else if ((c & 0xF8) == 0xF0)
        {
            codePoint = c & 0x07;
            length = 4;
        }
        else
        {
            return false; // Некорректный UTF-8
        }

        if (i + length > message.size())
            return false;

        // Собираем код символа из байтов
        for (size_t j = 1; j < length; j++)
        {
            unsigned char next =
                static_cast<unsigned char>(message[i + j]);

            if ((next & 0xC0) != 0x80)
                return false;

            codePoint = (codePoint << 6) | (next & 0x3F);
        }

        // Проверяем некорректные и недопустимые кодовые точки
        if ((length == 2 && codePoint < 0x80) ||
            (length == 3 && codePoint < 0x800) ||
            (length == 4 && codePoint < 0x10000) ||
            codePoint > 0x10FFFF ||
            (codePoint >= 0xD800 && codePoint <= 0xDFFF))
        {
            return false;
        }

        // Запрещаем управляющие символы
        if (codePoint < 32 || codePoint == 127)
            return false;

        characterCount++;

        if (characterCount > 64)
            return false;

        i += length;
    }

    // Последний символ должен быть точкой, ! или ?
    char lastCharacter = message.back();

    return lastCharacter == '.' ||
        lastCharacter == '!' ||
        lastCharacter == '?';
}


// Загрузка пользователей из файла
bool loadUsers(const std::string& filename)
{
    std::ifstream file(filename, std::ios::binary); // лучше открывать как binary

    if (!file.is_open())
    {
        std::cout << "Cannot open users.txt\n";
        return false;
    }

    std::string line;
    bool isFirstLine = true;

    while (std::getline(file, line))
    {
        // Удаляем UTF-8 BOM в начале первой строки, если он есть
        if (isFirstLine)
        {
            isFirstLine = false;
            if (line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF)
            {
                line.erase(0, 3);
            }
        }

        // Удаляем '\r' в конце строки (для файлов с CRLF)
        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        size_t separator = line.find(':');

        if (separator == std::string::npos)
            continue;

        std::string username = line.substr(0, separator);
        std::string password = line.substr(separator + 1);

        if (!username.empty() && !password.empty())
            users[username] = password;
    }

    return true;
}

// Проверка логина и пароля
bool authenticate(const std::string& username,
    const std::string& password)
{
    auto it = users.find(username);

    return it != users.end() && it->second == password;
}

// Проверка, не вошёл ли уже пользователь с таким именем
bool isUsernameActive(const std::string& username)
{
    for (const Client& client : clients)
    {
        if (client.username == username)
            return true;
    }

    return false;
}

// Формирование списка подключённых пользователей
std::string getActiveUsersList()
{
    std::lock_guard<std::mutex> lock(clientsMutex);

    std::string result = "Online users (" +
        std::to_string(clients.size()) + "): ";

    for (size_t i = 0; i < clients.size(); i++)
    {
        if (i > 0)
            result += ", ";

        result += clients[i].username;
    }

    return result;
}

// Рассылка сообщений
void broadcastMessage(const std::string& message, SOCKET sender)
{
    std::lock_guard<std::mutex> lock(clientsMutex);

    std::string data = message + "\n";

    for (const Client& client : clients)
    {
        if (client.socket == sender)
            continue;

        sendAll(client.socket, data);
    }
}

// Обработка клиента

void handleClient(SOCKET clientSocket)
{
    std::string username;
    std::string password;

    // Получаем логин и пароль
    if (!receiveLine(clientSocket, username) ||
        !receiveLine(clientSocket, password))
    {
        logEvent("Client disconnected before authentication");
        closesocket(clientSocket);
        return;
    }

    // Проверяем учётные данные
    if (!authenticate(username, password))
    {
        logEvent("Authentication failed: " + username);

        sendAll(clientSocket, "AUTH_FAIL\n");
        closesocket(clientSocket);
        return;
    }

    // Проверяем, не занят ли логин
    {
        std::lock_guard<std::mutex> lock(clientsMutex);

        if (isUsernameActive(username))
        {
            sendAll(clientSocket, "AUTH_FAIL\n");

            {
                std::lock_guard<std::mutex> coutLock(coutMutex);
                std::cout << "Username already active: "
                    << username << '\n';
            }

            logEvent("Login rejected: username already active: " + username);

            closesocket(clientSocket);
            return;
        }

        clients.push_back({ clientSocket, username });
    }

    // Подтверждаем авторизацию
    if (!sendAll(clientSocket, "AUTH_OK\n"))
    {
        {
            std::lock_guard<std::mutex> lock(clientsMutex);

            clients.erase(
                std::remove_if(
                    clients.begin(),
                    clients.end(),
                    [clientSocket](const Client& client)
                    {
                        return client.socket == clientSocket;
                    }
                ),
                clients.end()
            );
        }

        logEvent("Failed to send authentication confirmation to: " + username);

        closesocket(clientSocket);
        return;
    }

    logEvent("User authenticated: " + username);

    {
        std::lock_guard<std::mutex> lock(coutMutex);
        std::cout << username << " authorized\n";
    }

    std::string message;

    // Получаем сообщения от клиента
    while (receiveLine(clientSocket, message))
    {
        if (message == "/who")
        {
            std::string userList = getActiveUsersList();
            sendAll(clientSocket, userList + "\n");
            logEvent("User list requested by " + username);
            continue;
        }

        // Проверяем сообщение
        if (!isValidMessage(message))
        {
            logEvent("Invalid message from " + username);

            std::string errorMessage =
                "ERROR: Message must contain 1-64 characters, "
                "no control characters, and end with . ! or ?\n";

            sendAll(clientSocket, errorMessage);
            continue;
        }

        // Формируем сообщение
        std::string fullMessage = username + ": " + message;

        logEvent("Message from " + username + ": " + message);

        {
            std::lock_guard<std::mutex> lock(coutMutex);
            std::cout << fullMessage << std::endl;
        }

        // Рассылаем сообщение остальным пользователям
        broadcastMessage(fullMessage, clientSocket);
    }

    // Удаляем клиента из списка
    {
        std::lock_guard<std::mutex> lock(clientsMutex);

        clients.erase(
            std::remove_if(
                clients.begin(),
                clients.end(),
                [clientSocket](const Client& client)
                {
                    return client.socket == clientSocket;
                }
            ),
            clients.end()
        );
    }

    logEvent("User disconnected: " + username);

    closesocket(clientSocket);

    {
        std::lock_guard<std::mutex> lock(coutMutex);
        std::cout << username << " disconnected\n";
    }
}


int main()
{
    if (!loadServerConfig())
        return 1;

    if (!loadUsers(usersFile))
        return 1;

    std::cout << "Users loaded: " << users.size() << '\n';
    std::cout << "Port: " << serverPort << '\n';

    std::cout << "Users loaded: " << users.size() << '\n';

    WSADATA wsaData;

    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
    {
        std::cout << "WSAStartup failed\n";
        return 1;
    }

    SOCKET serverSocket = socket(
        AF_INET,
        SOCK_STREAM,
        IPPROTO_TCP
    );

    if (serverSocket == INVALID_SOCKET)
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
    serverAddress.sin_addr.s_addr = INADDR_ANY;

    if (bind(
        serverSocket,
        (sockaddr*)&serverAddress,
        sizeof(serverAddress)
    ) == SOCKET_ERROR)
    {
        std::cout << "Bind failed\n";
        closesocket(serverSocket);
        WSACleanup();
        return 1;
    }

    if (listen(serverSocket, SOMAXCONN) == SOCKET_ERROR)
    {
        std::cout << "Listen failed\n";
        closesocket(serverSocket);
        WSACleanup();
        return 1;
    }

    std::cout << "Server is running on port " << serverPort << '\n';

    logEvent("Server started on port " + std::to_string(serverPort));

    while (true)
    {
        SOCKET clientSocket = accept(
            serverSocket,
            nullptr,
            nullptr
        );

        if (clientSocket == INVALID_SOCKET)
        {
            std::cout << "Accept failed\n";
            continue;
        }

        std::thread(
            handleClient,
            clientSocket
        ).detach();
    }

    closesocket(serverSocket);
    WSACleanup();

    return 0;
}
