#ifndef FLEXQL_H
#define FLEXQL_H

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque database handle */
typedef struct FlexQL FlexQL;

/* Error codes */
#define FLEXQL_OK    0
#define FLEXQL_ERROR 1

/*
 * flexql_open - Establish a connection to the FlexQL server.
 * @host: Hostname or IP address of the server.
 * @port: Port number the server is listening on.
 * @db:   Output pointer to the database handle.
 * Returns FLEXQL_OK on success, FLEXQL_ERROR on failure.
 */
int flexql_open(const char *host, int port, FlexQL **db);

/*
 * flexql_close - Close the connection and free resources.
 * @db: Database handle.
 * Returns FLEXQL_OK on success, FLEXQL_ERROR on failure.
 */
int flexql_close(FlexQL *db);

/*
 * flexql_exec - Execute an SQL statement.
 * @db:       Open database connection.
 * @sql:      SQL statement to execute.
 * @callback: Function invoked for each result row (may be NULL).
 * @arg:      User data passed to callback.
 * @errmsg:   Error message pointer (set on failure).
 * Returns FLEXQL_OK on success, FLEXQL_ERROR on failure.
 */
int flexql_exec(
    FlexQL *db,
    const char *sql,
    int (*callback)(void*, int, char**, char**),
    void *arg,
    char **errmsg
);

/*
 * flexql_free - Free memory allocated by FlexQL.
 * @ptr: Pointer to free.
 */
void flexql_free(void *ptr);

#ifdef __cplusplus
}
#endif

#endif /* FLEXQL_H */
