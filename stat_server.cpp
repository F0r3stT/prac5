#include "stat_server.h"
#include <iostream>
#include <sstream>
#include <cstring>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <vector>
#include <random>
#include <ctime>
#include <algorithm>
#include <iomanip>

using namespace std;

// Конструктор
StatServer::StatServer(int port, const string& dbHost, int dbPort) 
    : port(port), serverSocket(-1), dbClient(dbHost, dbPort), globalIdCounter(0) {}

StatServer::~StatServer() {
    if (serverSocket >= 0) close(serverSocket);
}

string StatServer::generateId() {
    static random_device dev;
    static mt19937 generator(dev());
    uniform_int_distribution<int> dist(0, 99999999);
    return to_string(dist(generator));
}

vector<StatRecord> StatServer::loadAllRecords() {
    vector<StatRecord> records;
    string raw; 
    try {
        raw = dbClient.getAll(tableName);
    } catch (...) {
        return records;
    }

    if (raw.empty()) return records;

    size_t st = 0;
    while (st < raw.length()) {
        size_t end = raw.find(';', st);
        if (end == string::npos) end = raw.length();

        string segment = raw.substr(st, end - st);
        st = end + 1;

        if (segment.empty()) continue;

        size_t eq = segment.find('=');
        if (eq == string::npos) continue;

        string valPart = segment.substr(eq + 1);

        size_t p1 = valPart.find('|');
        if (p1 == string::npos) continue;
        size_t p2 = valPart.find('|', p1 + 1);
        if (p2 == string::npos) continue;
        size_t p3 = valPart.find('|', p2 + 1);
        if (p3 == string::npos) continue;

        StatRecord rec;
        rec.ip = valPart.substr(0, p1);
        rec.originalUrl = valPart.substr(p1 + 1, p2 - (p1 + 1));
        rec.shortCode = valPart.substr(p2 + 1, p3 - (p2 + 1));
        string timeVal = valPart.substr(p3 + 1);

        try {
            rec.timestamp = stol(timeVal);
        } catch (...) {
            rec.timestamp = 0;
        }

        records.push_back(rec);
    }
    return records;
}

//преобразование времени в интервал 
string StatServer::formatTimeInterval(long timestamp) {
    if (timestamp == 0) return "Unknown";
    
    time_t t = (time_t)timestamp;
    struct tm* tm_info = localtime(&t);
    
    char buffer[64];
    strftime(buffer, sizeof(buffer), "%H:%M", tm_info);
    string startT = buffer;
    
    //+1 минута для конца интервала
    t += 60;
    tm_info = localtime(&t);
    strftime(buffer, sizeof(buffer), "%H:%M", tm_info);
    string endT = buffer;
    
    return startT + "-" + endT;
}

// Парсинг JSON списка измерений
vector<string> StatServer::parseDimensions(const string& jsonBody) {
    vector<string> dims;
    size_t stPos = jsonBody.find("[");
    size_t endPos = jsonBody.find("]");
    
    if (stPos == string::npos || endPos == string::npos) {
        return {}; //возвращаем пустой список если не нашли массив
    }
    
    string content = jsonBody.substr(stPos + 1, endPos - stPos - 1);
    stringstream ss(content);
    string segment;
    
    while(getline(ss, segment, ',')) {
        string clean;
        for (char c : segment) {
            if (c != '"' && c != ' ' && c != '\n' && c != '\r' && c != '\t') {
                clean += c;
            }
        }
        if (!clean.empty()) dims.push_back(clean);
    }
    return dims;
}

//рекурсивное построение дерева
void StatServer::buildTreeRecursive(ReportNode* node, const vector<StatRecord>& records, const vector<string>& dimensions, int dimIndex) {
    // Количество записей, попавших в этот узел 
    node->count = (int)records.size(); 

    // Базовый случай: если измерения кончились или записей нет
    if (dimIndex >= dimensions.size() || records.empty()) {
        return;
    }

    string currentDim = dimensions[dimIndex];
    
    map<string, vector<StatRecord>> groups;
    
    for (const auto& rec : records) {
        string key;
        if (currentDim == "URL") {
            key = rec.originalUrl + " (" + rec.shortCode + ")";
        } else if (currentDim == "SourceIP") {
            key = rec.ip;
        } else if (currentDim == "TimeInterval") {
            key = formatTimeInterval(rec.timestamp);
        } else {
            key = "Unknown";
        }
        groups[key].push_back(rec);
    }

    //Создаем дочерние узлы
    for (const auto& entry : groups) {
        string groupKey = entry.first;
        const vector<StatRecord>& groupRecords = entry.second;
        
        ReportNode* child = new ReportNode();
        child->dimensionType = currentDim;
        child->value = groupKey;
        
        //cвязываем с родителем 
        node->child[groupKey] = child;
        
        buildTreeRecursive(child, groupRecords, dimensions, dimIndex + 1);
    }
}

void flattenTree(ReportNode* node, int parentId, int& idCounter, vector<ReportNode*>& outList) {

    for (auto& pair : node->child) {
        ReportNode* child = pair.second;
        
        idCounter++;
        child->id = idCounter;
        child->pid = parentId; 
        
        outList.push_back(child);
        
        flattenTree(child, child->id, idCounter, outList);
    }
}

void StatServer::handleClient(int clientSocket) {
    char buffer[4096];
    memset(buffer, 0, sizeof(buffer));
    
    ssize_t bytesRead = recv(clientSocket, buffer, sizeof(buffer) - 1, 0);
    if (bytesRead <= 0) {
        close(clientSocket);
        return;
    }

    string request(buffer);
    string body;
    size_t bodyPos = request.find("\r\n\r\n");
    if (bodyPos != string::npos) {
        body = request.substr(bodyPos + 4);
    }

    stringstream ss(request);
    string meth, path;
    ss >> meth >> path;

    string response;

    //Сохранение статистики
    if (meth == "POST" && path == "/") {
        if (!body.empty()) {
            dbClient.saveUrl(tableName, generateId(), body);
            response = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n";
        } else {
            response = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n";
        }
    }
    //Генерация отчета
    else if (meth == "POST" && path == "/report") {
        try {
            vector<string> dimensions = parseDimensions(body);
            if (dimensions.empty()) {
                dimensions = {"URL", "SourceIP", "TimeInterval"};
            }

            vector<StatRecord> records = loadAllRecords();

            ReportNode root; 
            // Фиктивный корень
            root.id = 0;
            buildTreeRecursive(&root, records, dimensions, 0);

            //превращаем дерево в плоский список
            vector<ReportNode*> flatList;
            int idCounter = 0;
            flattenTree(&root, 0, idCounter, flatList);

            //json
            stringstream json;
            json << "[\n";
            for (size_t i = 0; i < flatList.size(); ++i) {
                ReportNode* n = flatList[i];
                
                json << "  {\n";
                json << "    \"Id\": " << n->id << ",\n";
                
                if (n->pid == 0) 
                    json << "    \"Pid\": null,\n";
                else 
                    json << "    \"Pid\": " << n->pid << ",\n";
                
                string u = "null", s = "null", t = "null";
                
                if (n->dimensionType == "URL") 
                    u = "\"" + n->value + "\"";
                else if (n->dimensionType == "SourceIP") 
                    s = "\"" + n->value + "\"";
                else if (n->dimensionType == "TimeInterval") 
                    t = "\"" + n->value + "\"";
                
                json << "    \"URL\": " << u << ",\n";
                json << "    \"SourceIP\": " << s << ",\n";
                json << "    \"TimeInterval\": " << t << ",\n";
                json << "    \"Count\": " << n->count << "\n";
                
                json << "  }";
                if (i < flatList.size() - 1) json << ",";
                json << "\n";
            }
            json << "]";

            string jsonStr = json.str();
            response = "HTTP/1.1 200 OK\r\n"
                       "Content-Type: application/json\r\n"
                       "Content-Length: " + to_string(jsonStr.length()) + "\r\n"
                       "Connection: close\r\n\r\n" + jsonStr;

        } catch (const exception& e) {
            string err = e.what();
            response = "HTTP/1.1 500 Internal Error\r\nContent-Length: " + to_string(err.length()) + "\r\nConnection: close\r\n\r\n" + err;
        }
    }
    else {
        response = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
    }

    send(clientSocket, response.c_str(), response.length(), 0);
    close(clientSocket);
}

void StatServer::run() {
    serverSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (serverSocket < 0) return;

    int opt = 1;
    setsockopt(serverSocket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (bind(serverSocket, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        cout << "Error: Bind failed on port " << port << endl;
        return;
    }

    if (listen(serverSocket, 10) < 0) return;

    cout << "Stat Server running on port " << port << endl;

    while (true) {
        struct sockaddr_in clientAddr;
        socklen_t len = sizeof(clientAddr);
        int clientSock = accept(serverSocket, (struct sockaddr*)&clientAddr, &len);
        if (clientSock >= 0) {
            handleClient(clientSock);
        }
    }
}