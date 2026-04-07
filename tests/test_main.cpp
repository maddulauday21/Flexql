#include <cstdio>
#include <cstdlib>
#include "common/flexql.h"

static int callback(void* /*data*/, int col_count, char **values, char **col_names) {
    for (int i = 0; i < col_count; ++i)
        printf("%s = %s\n", col_names[i], values[i] ? values[i] : "NULL");
    printf("\n");
    return 0;
}

int main() {
    FlexQL *db;
    char *errMsg = nullptr;

    int rc = flexql_open("127.0.0.1", 9000, &db);
    if (rc != FLEXQL_OK) {
        printf("Cannot connect to FlexQL server\n");
        return 1;
    }
    printf("Connected to FlexQL server\n\n");

    /* Create table */
    rc = flexql_exec(db,
        "CREATE TABLE STUDENT("
        "ID INT PRIMARY KEY NOT NULL,"
        "FIRST_NAME TEXT NOT NULL,"
        "LAST_NAME TEXT NOT NULL,"
        "EMAIL TEXT NOT NULL);",
        nullptr, nullptr, &errMsg);
    if (rc != FLEXQL_OK) {
        printf("SQL error: %s\n", errMsg);
        flexql_free(errMsg);
    }

    /* Insert records */
    rc = flexql_exec(db,
        "INSERT INTO STUDENT VALUES(1,'John','Doe','john@gmail.com');",
        nullptr, nullptr, &errMsg);
    if (rc != FLEXQL_OK) { printf("SQL error: %s\n", errMsg); flexql_free(errMsg); }

    rc = flexql_exec(db,
        "INSERT INTO STUDENT VALUES(2,'Alice','Smith','alice@gmail.com');",
        nullptr, nullptr, &errMsg);
    if (rc != FLEXQL_OK) { printf("SQL error: %s\n", errMsg); flexql_free(errMsg); }

    /* Query data */
    rc = flexql_exec(db, "SELECT * FROM STUDENT;", callback, nullptr, &errMsg);
    if (rc != FLEXQL_OK) { printf("SQL error: %s\n", errMsg); flexql_free(errMsg); }

    printf("Query executed successfully\n");

    flexql_close(db);
    return 0;
}
