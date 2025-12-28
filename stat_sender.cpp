#include "stat_sender.h"
#include <iostream>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cstring>
#include <sstream>
#include <netdb.h> 

using namespace std;

void StatSender::sendStat(const string& statHost, int statPort, const string& ip, const string& originalUrl, const string& shortCode, long timestamp) {
    
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) 
        return; 

    struct sockaddr_in serv_addr;
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(statPort);


    if (inet_pton(AF_INET, statHost.c_str(), &serv_addr.sin_addr) <= 0) {
        struct hostent* server = gethostbyname(statHost.c_str());
        if (server == nullptr) {
            close(sock);
            return;
        }
        memcpy(&serv_addr.sin_addr.s_addr, server->h_addr, server->h_length);
    }

    if (connect(sock, (struct sockaddr*)&serv_addr, sizeof(serv_addr)) < 0) 
    {
        close(sock);
        return;
    }

    string body = ip + "|" + originalUrl + "|" + shortCode + "|" + to_string(timestamp);
    
    stringstream request;
    request << "POST / HTTP/1.1\r\n";
    request << "Host: " << statHost << "\r\n";
    request << "Content-Length: " << body.length() << "\r\n";
    request << "Connection: close\r\n\r\n";
    request << body;

    string reqStr = request.str();
    send(sock, reqStr.c_str(), reqStr.length(), 0);

    close(sock);
}