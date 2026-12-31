/* Calls one of the SDK's service or run history functions and prints what it returned and the last error:
   actions <savedb|rebuilddb|update|exit|save-history|delete-history>
   actions <get|inc> <full path>, actions set <full path> <count>
   actions runs <search>: "count date-run highlighted-name full-path" for every result. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Everything.h"

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    const char *what = argv[1], *arg = argc > 2 ? argv[2] : NULL;
    unsigned value;
    if (!strcmp(what, "savedb")) value = Everything_SaveDB();
    else if (!strcmp(what, "rebuilddb")) value = Everything_RebuildDB();
    else if (!strcmp(what, "update")) value = Everything_UpdateAllFolderIndexes();
    else if (!strcmp(what, "exit")) value = Everything_Exit();
    else if (!strcmp(what, "save-history")) value = Everything_SaveRunHistory();
    else if (!strcmp(what, "delete-history")) value = Everything_DeleteRunHistory();
    else if (!strcmp(what, "get")) value = Everything_GetRunCountFromFileNameA(arg);
    else if (!strcmp(what, "inc")) value = Everything_IncRunCountFromFileNameA(arg);
    else if (!strcmp(what, "set") && argc > 3) value = Everything_SetRunCountFromFileNameA(arg, (DWORD)strtoul(argv[3], NULL, 10));
    else if (!strcmp(what, "runs") && arg) {
        Everything_SetSearchA(arg);
        Everything_SetRequestFlags(EVERYTHING_REQUEST_RUN_COUNT | EVERYTHING_REQUEST_DATE_RUN | EVERYTHING_REQUEST_HIGHLIGHTED_FILE_NAME);
        if (!Everything_QueryA(TRUE)) {
            fprintf(stderr, "query failed: error %u\n", Everything_GetLastError());
            return 1;
        }
        for (DWORD i = 0; i < Everything_GetNumResults(); i++) {
            char path[4096];
            FILETIME ran;
            Everything_GetResultFullPathNameA(i, path, sizeof path);
            if (!Everything_GetResultDateRun(i, &ran)) return 1;
            printf("%u\t%llu\t%s\t%s\n", Everything_GetResultRunCount(i),
                   (unsigned long long)ran.dwHighDateTime << 32 | ran.dwLowDateTime,
                   Everything_GetResultHighlightedFileNameA(i), path);
        }
        Everything_CleanUp();
        return 0;
    } else return 2;
    printf("%u %u\n", value, Everything_GetLastError());
    return 0;
}
