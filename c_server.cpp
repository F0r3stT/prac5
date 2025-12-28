#include "c_server.h"
#include "stat_sender.h" 
#include <iostream>
#include <sstream>
#include <cstring>
#include <cstdlib>      
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <ctime>
#include <arpa/inet.h>

using namespace std;

HttpServer::HttpServer(int port, UrlShortener& shortener) 
    : port(port), serverSocket(-1), shortener(shortener) {}

HttpServer::~HttpServer() {
    if (serverSocket >= 0) 
        close(serverSocket);
}

void HttpServer::handleClient(int clientSocket) {
    
    struct sockaddr_in addr; 
    socklen_t addr_size = sizeof(struct sockaddr_in); 
    getpeername(clientSocket, (struct sockaddr *)&addr, &addr_size); 
    char* clientIp = inet_ntoa(addr.sin_addr); 
    string ipStr(clientIp);

    char buffer[4096];
    memset(buffer, 0, sizeof(buffer));
    
    size_t bytesRead = recv(clientSocket, buffer, sizeof(buffer) - 1, 0);
    if (bytesRead <= 0) {
        close(clientSocket);
        return;
    }
    
    string request(buffer);

    istringstream iss(request); 
    string meth, path;
    iss >> meth >> path;
    
    string response;
    
    // POST - Создание короткой ссылки
    if (meth == "POST" && path == "/") {
        string body;
        size_t bodyPos = request.find("\r\n\r\n");

        if (bodyPos != string::npos) {
            body = request.substr(bodyPos + 4);
        }
        
        if (!body.empty() && body.back() == '\n') 
            body.pop_back();
        if (!body.empty() && body.back() == '\r') 
            body.pop_back();

        if (body.empty()) {
            response = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\nURL is empty";
        } else {
            try {
                string code = shortener.shortenUrl(body);
                // Формируем ссылку для ответа
                string fullShortUrl = "http://localhost:" + to_string(port) + "/" + code + "\n"; 
                
                response = "HTTP/1.1 200 OK\r\n"
                           "Content-Type: text/plain\r\n"
                           "Connection: close\r\n\r\n" + fullShortUrl + "\n";
                           
                cout << "Сокращено: " << body << " -> " << code << endl;
            } 
            catch (const exception& e) {
                response = "HTTP/1.1 500 Internal Error\r\nConnection: close\r\n\r\n" + string(e.what());
            }
        }
    }
    // GET - Редирект и отправка статистики
    else if (meth == "GET" && path.length() > 1 && path[0] == '/') {
        string code = path.substr(1); 
        string originalUrl = shortener.getOriginalUrl(code); 
        
        if (!originalUrl.empty()) {
            long now = time(0);
            
            // --- ВАЖНОЕ ИСПРАВЛЕНИЕ: Читаем хост из переменной окружения ---
            const char* statHostEnv = std::getenv("STAT_HOST");
            string statHost = statHostEnv ? statHostEnv : "127.0.0.1";
            
            // Отправляем на statHost (в Docker это будет "stat_service"), а не на 127.0.0.1
            StatSender::sendStat(statHost, 8082, ipStr, originalUrl, code, now); 

            response = "HTTP/1.1 302 Found\r\n"
                       "Location: " + originalUrl + "\r\n"
                       "Connection: close\r\n\r\n";
            cout << "Редирект: " << code << " -> " << originalUrl << endl;
        } else {
            response = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\nLink not found";
        }
    }
    else {
        response = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\nNot Found";
    }

    send(clientSocket, response.c_str(), response.length(), 0); 
    close(clientSocket);
}

void HttpServer::run() {
    serverSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (serverSocket < 0) {
        cout << "Ошибка создания сокета" << endl;
        return;
    }
    
    int opt = 1;
    setsockopt(serverSocket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)); 
    
    struct sockaddr_in addr;
    addr.sin_family = AF_INET; 
    addr.sin_addr.s_addr = INADDR_ANY; 
    addr.sin_port = htons(port); 
    
    if (bind(serverSocket, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        cout << "Ошибка bind" << endl;
        return;
    }
    
    if (listen(serverSocket, 10) < 0) {
        cout << "Ошибка listen" << endl;
        return;
    }
    
    cout << "HTTP Сервер запущен на порту " << port << endl;
    
    while (true) {
        struct sockaddr_in clientAddr;
        socklen_t len = sizeof(clientAddr); 
        int clientSock = accept(serverSocket, (struct sockaddr*)&clientAddr, &len);
        
        if (clientSock >= 0) {
            handleClient(clientSock);
        }
    }
}