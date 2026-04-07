#include "common/flexql.h"
#include "network/protocol.h"

#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sstream>

/* ---------- opaque handle definition ---------- */

struct FlexQL {
    int sock_fd;
};

/* ---------- API implementation ---------- */

int flexql_open(const char *host, int port, FlexQL **db) {
    if (!host || !db) return FLEXQL_ERROR;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return FLEXQL_ERROR;

    int opt = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(static_cast<uint16_t>(port));

    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        struct hostent *he = gethostbyname(host);
        if (!he) { close(fd); return FLEXQL_ERROR; }
        std::memcpy(&addr.sin_addr, he->h_addr_list[0], he->h_length);
    }

    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return FLEXQL_ERROR;
    }

    *db = new FlexQL{fd};
    return FLEXQL_OK;
}

int flexql_close(FlexQL *db) {
    if (!db) return FLEXQL_ERROR;
    close(db->sock_fd);
    delete db;
    return FLEXQL_OK;
}

int flexql_exec(FlexQL *db,
                const char *sql,
                int (*callback)(void*, int, char**, char**),
                void *arg,
                char **errmsg) {
    if (!db || !sql) {
        if (errmsg) *errmsg = strdup("Invalid arguments");
        return FLEXQL_ERROR;
    }
    if (errmsg) *errmsg = nullptr;

    /* Send the query */
    if (!flexql::send_message(db->sock_fd, flexql::MsgType::MSG_QUERY, sql)) {
        if (errmsg) *errmsg = strdup("Failed to send query");
        return FLEXQL_ERROR;
    }

    /* Read first response */
    flexql::MsgType type;
    std::string payload;
    if (!flexql::recv_message(db->sock_fd, type, payload)) {
        if (errmsg) *errmsg = strdup("Failed to receive response");
        return FLEXQL_ERROR;
    }

    if (type == flexql::MsgType::MSG_ERROR) {
        if (errmsg) *errmsg = strdup(payload.c_str());
        return FLEXQL_ERROR;
    }
    if (type == flexql::MsgType::MSG_OK)
        return FLEXQL_OK;

    /* Result set: COLINFO followed by ROW* followed by END */
    if (type == flexql::MsgType::MSG_COLINFO) {
        std::vector<std::string> col_names;
        { std::istringstream ss(payload); std::string c;
          while (std::getline(ss, c, '\t')) col_names.push_back(c); }

        while (true) {
            if (!flexql::recv_message(db->sock_fd, type, payload)) {
                if (errmsg) *errmsg = strdup("Connection lost during result set");
                return FLEXQL_ERROR;
            }
            if (type == flexql::MsgType::MSG_END) break;
            if (type == flexql::MsgType::MSG_ERROR) {
                if (errmsg) *errmsg = strdup(payload.c_str());
                return FLEXQL_ERROR;
            }

            if (type == flexql::MsgType::MSG_ROW && callback) {
                std::vector<std::string> vals;
                { std::istringstream ss(payload); std::string v;
                  while (std::getline(ss, v, '\t')) vals.push_back(v); }

                int ncols = static_cast<int>(col_names.size());
                std::vector<char*> vp(ncols), np(ncols);
                for (int i = 0; i < ncols; ++i) {
                    vp[i] = (i < static_cast<int>(vals.size()))
                             ? const_cast<char*>(vals[i].c_str()) : nullptr;
                    np[i] = const_cast<char*>(col_names[i].c_str());
                }

                if (callback(arg, ncols, vp.data(), np.data()) != 0) {
                    /* Abort: drain remaining messages */
                    while (flexql::recv_message(db->sock_fd, type, payload)) {
                        if (type == flexql::MsgType::MSG_END) break;
                    }
                    break;
                }
            }
        }
    }
    return FLEXQL_OK;
}

void flexql_free(void *ptr) {
    free(ptr);
}
