#include "network/protocol.h"

#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cstring>
#include <vector>

namespace flexql {

bool send_message(int fd, MsgType type, const std::string &payload) {
    std::vector<uint8_t> buffer;
    buffer.reserve(4 + 1 + payload.size());

    uint32_t len = htonl(static_cast<uint32_t>(payload.size()));
    uint8_t t = static_cast<uint8_t>(type);

    /* Append length (4 bytes), type (1 byte), and payload */
    auto len_ptr = reinterpret_cast<const uint8_t*>(&len);
    buffer.insert(buffer.end(), len_ptr, len_ptr + 4);
    buffer.push_back(t);
    buffer.insert(buffer.end(), payload.begin(), payload.end());

    /* Send entire buffer in one loop */
    size_t sent = 0;
    while (sent < buffer.size()) {
        ssize_t n = ::send(fd, buffer.data() + sent, buffer.size() - sent, 0);
        if (n <= 0) return false;
        sent += n;
    }
    return true;
}

bool recv_message(int fd, MsgType &type, std::string &payload) {
    /* Read 4-byte length */
    uint32_t len_net;
    size_t received = 0;
    while (received < 4) {
        ssize_t n = ::recv(fd, reinterpret_cast<char*>(&len_net) + received, 4 - received, 0);
        if (n <= 0) return false;
        received += n;
    }
    uint32_t len = ntohl(len_net);

    /* Read 1-byte type */
    uint8_t t;
    if (::recv(fd, &t, 1, 0) != 1) return false;
    type = static_cast<MsgType>(t);

    /* Read payload */
    payload.resize(len);
    received = 0;
    while (received < len) {
        ssize_t n = ::recv(fd, &payload[received], len - received, 0);
        if (n <= 0) return false;
        received += n;
    }
    return true;
}

void frame_message(std::string &buffer, MsgType type, const std::string &payload) {
    uint32_t len = htonl(static_cast<uint32_t>(payload.size()));
    /* Append 4-byte length */
    buffer.append(reinterpret_cast<const char*>(&len), 4);
    /* Append 1-byte type */
    buffer += static_cast<char>(static_cast<uint8_t>(type));
    /* Append payload */
    buffer.append(payload);
}

bool send_raw(int fd, const std::string &buffer) {
    size_t sent = 0;
    while (sent < buffer.size()) {
        ssize_t n = ::send(fd, buffer.data() + sent, buffer.size() - sent, 0);
        if (n <= 0) return false;
        sent += n;
    }
    return true;
}

} // namespace flexql
