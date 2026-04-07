#ifndef FLEXQL_PROTOCOL_H
#define FLEXQL_PROTOCOL_H

#include <string>
#include <cstdint>

namespace flexql {

/* Message types for the wire protocol */
enum class MsgType : uint8_t {
    MSG_QUERY   = 0x01,  // client -> server: SQL query
    MSG_ROW     = 0x02,  // server -> client: one result row
    MSG_ERROR   = 0x03,  // server -> client: error message
    MSG_OK      = 0x04,  // server -> client: command succeeded (no rows)
    MSG_END     = 0x05,  // server -> client: end of result set
    MSG_COLINFO = 0x06   // server -> client: column names for result set
};

/*
 * Wire format:
 *   [4 bytes: payload length (network byte order)]
 *   [1 byte:  message type]
 *   [N bytes: payload]
 */

/* Send a message on a socket fd. Returns true on success. */
bool send_message(int fd, MsgType type, const std::string &payload);

/* Receive a message from a socket fd. Returns true on success. */
bool recv_message(int fd, MsgType &type, std::string &payload);

/* Append a framed message to a buffer (for batched sending). */
void frame_message(std::string &buffer, MsgType type, const std::string &payload);

/* Send a raw byte buffer on a socket fd. Returns true on success. */
bool send_raw(int fd, const std::string &buffer);

} // namespace flexql

#endif // FLEXQL_PROTOCOL_H
