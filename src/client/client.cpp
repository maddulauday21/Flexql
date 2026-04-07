#include "common/flexql.h"
#include <iostream>
#include <string>
#include <cstdlib>

static int print_callback(void* /*data*/, int col_count, char **values, char **col_names) {
    for (int i = 0; i < col_count; ++i)
        std::cout << col_names[i] << " = " << (values[i] ? values[i] : "NULL") << "\n";
    std::cout << "\n";
    return 0;
}

int main(int argc, char *argv[]) {
    if (argc < 3) {
        std::cerr << "Usage: flexql-client <host> <port>\n";
        return 1;
    }

    const char *host = argv[1];
    int port = std::atoi(argv[2]);

    FlexQL *db = nullptr;
    if (flexql_open(host, port, &db) != FLEXQL_OK) {
        std::cerr << "Cannot connect to FlexQL server\n";
        return 1;
    }

    std::cout << "Connected to FlexQL server\n\n";

    std::string query;
    while (true) {
        std::cout << (query.empty() ? "flexql> " : "   ...> ");
        std::string line;
        if (!std::getline(std::cin, line)) break;

        if (line == ".exit" || line == ".quit") break;

        query += line;

        /* Statement complete when it ends with ';' */
        auto end = query.find_last_not_of(" \t\n\r");
        if (end == std::string::npos || query[end] != ';') {
            query += ' ';
            continue;
        }

        char *errmsg = nullptr;
        int rc = flexql_exec(db, query.c_str(), print_callback, nullptr, &errmsg);
        if (rc != FLEXQL_OK) {
            std::cerr << "Error: " << (errmsg ? errmsg : "unknown error") << "\n";
            if (errmsg) flexql_free(errmsg);
        }
        query.clear();
    }

    flexql_close(db);
    std::cout << "Connection closed\n";
    return 0;
}
