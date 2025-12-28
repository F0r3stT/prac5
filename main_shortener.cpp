#include "c_server.h"
#include "shortener.h"
#include <iostream>
#include <cstdlib>

using namespace std;

int main() {
    const char* dbHostEnv = std::getenv("DB_HOST");
    string dbHost = dbHostEnv ? dbHostEnv : "127.0.0.1";
    int dbPort = 6379;

    int serverPort = 8080;

    cout << "Инициализация сервиса сокращения ссылок..." << endl;

    try {
        UrlShortener shortener(dbHost, dbPort);

        HttpServer server(serverPort, shortener);
        
        server.run();
    } 
    catch (const exception& e) {
        cout << "Критическая ошибка запуска: " << e.what() << endl;
        return 1;
    }

    return 0;
}