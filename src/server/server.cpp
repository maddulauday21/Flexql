#include "storage/storage.h"
#include "query/executor.h"
#include "cache/cache.h"
#include "parser/tokenizer.h"
#include "parser/parser.h"
#include "network/protocol.h"
#include "concurrency/thread_pool.h"
#include "expiration/expiration.h"

#include <iostream>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

using namespace flexql;

static StorageEngine   g_storage;
static QueryCache      g_cache(4096);
static ThreadPool      g_scan_pool(std::thread::hardware_concurrency() > 0 ? std::thread::hardware_concurrency() : 8);
static std::atomic<bool> g_running{true};

/* ------------------------------------------------------------------ */

static void handle_client(int fd) {
    QueryExecutor executor(g_storage, g_cache, g_scan_pool);

    while (true) {
        MsgType type;
        std::string payload;
        if (!recv_message(fd, type, payload)) break;
        if (type != MsgType::MSG_QUERY) {
            send_message(fd, MsgType::MSG_ERROR, "Expected query message");
            continue;
        }

        try {
            Tokenizer tok(payload);
            auto tokens = tok.tokenize();
            Parser parser(tokens);
            auto stmt = parser.parse();
            QueryResult result = executor.execute(*stmt, payload);

            if (!result.success) {
                send_message(fd, MsgType::MSG_ERROR, result.error);
            } else if (result.column_names.empty()) {
                send_message(fd, MsgType::MSG_OK, "OK");
            } else {
                /* Column info */
                std::string col_info;
                for (size_t i = 0; i < result.column_names.size(); ++i) {
                    if (i) col_info += '\t';
                    col_info += result.column_names[i];
                }
                send_message(fd, MsgType::MSG_COLINFO, col_info);

                /* === Send payload over wire natively! === */
                if (!result.network_buffers.empty()) {
                    for (const auto &buf : result.network_buffers) {
                        if (!buf.empty()) {
                            send_raw(fd, buf);
                        }
                    }
                    std::string end_msg;
                    frame_message(end_msg, MsgType::MSG_END, "");
                    send_raw(fd, end_msg);
                } else {
                    /* Rows — batch framed messages to reduce syscalls */
                    std::string send_buf;
                    send_buf.reserve(65536);
                    std::string row_buf;
                    row_buf.reserve(256);
                    for (const auto &row : result.rows) {
                        row_buf.clear();
                        for (size_t i = 0; i < row.values.size(); ++i) {
                            if (i) row_buf += '\t';
                            row_buf += row.values[i];
                        }
                        frame_message(send_buf, MsgType::MSG_ROW, row_buf);
                        if (send_buf.size() > 32768) {
                            send_raw(fd, send_buf);
                            send_buf.clear();
                        }
                    }
                    frame_message(send_buf, MsgType::MSG_END, "");
                    if (!send_buf.empty()) {
                        send_raw(fd, send_buf);
                    }
                }
            }
        } catch (const ParseError &e) {
            send_message(fd, MsgType::MSG_ERROR, std::string("Parse error: ") + e.what());
        } catch (const std::exception &e) {
            send_message(fd, MsgType::MSG_ERROR, std::string("Error: ") + e.what());
        }
    }
    close(fd);
}

/* ------------------------------------------------------------------ */

static void on_signal(int) { g_running.store(false); }

int main(int argc, char *argv[]) {
    int port = 9000;
    if (argc >= 2) port = std::atoi(argv[1]);

    std::signal(SIGINT,  on_signal);
    std::signal(SIGPIPE, SIG_IGN);

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { std::cerr << "socket() failed\n"; return 1; }

    int opt = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(static_cast<uint16_t>(port));

    if (bind(sfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "bind() failed on port " << port << "\n";
        close(sfd); return 1;
    }
    if (listen(sfd, 128) < 0) {
        std::cerr << "listen() failed\n";
        close(sfd); return 1;
    }

    std::cout << "FlexQL server listening on port " << port << "\n";

    ThreadPool pool(8);
    ExpirationManager expiry(g_storage, 60);
    expiry.start();

    while (g_running.load()) {
        sockaddr_in cli{};
        socklen_t len = sizeof(cli);
        int cfd = accept(sfd, reinterpret_cast<sockaddr*>(&cli), &len);
        if (cfd < 0) { if (g_running.load()) std::cerr << "accept() failed\n"; continue; }

        int nodelay_opt = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nodelay_opt, sizeof(nodelay_opt));

        pool.submit([cfd]() { handle_client(cfd); });
    }

    expiry.stop();
    pool.shutdown();
    g_scan_pool.shutdown();
    close(sfd);
    std::cout << "Server shut down.\n";
    return 0;
}
