/* Prints what the SDK functions return for one search, for comparing with `es`: check <search> [sort] [max] [offset]. */
#include <stdio.h>
#include <stdlib.h>
#include "Everything.h"

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    Everything_SetSearchA(argv[1]);
    Everything_SetRequestFlags(EVERYTHING_REQUEST_FILE_NAME | EVERYTHING_REQUEST_PATH | EVERYTHING_REQUEST_SIZE |
                               EVERYTHING_REQUEST_DATE_MODIFIED);
    if (argc > 2) Everything_SetSort((DWORD)atoi(argv[2]));
    if (argc > 3) Everything_SetMax((DWORD)strtoul(argv[3], NULL, 10));
    if (argc > 4) Everything_SetOffset((DWORD)strtoul(argv[4], NULL, 10));
    if (!Everything_QueryA(TRUE)) {
        fprintf(stderr, "query failed: error %u\n", Everything_GetLastError());
        return 1;
    }
    printf("total %u shown %u files %u folders %u total files %u total folders %u\n", Everything_GetTotResults(),
           Everything_GetNumResults(), Everything_GetNumFileResults(), Everything_GetNumFolderResults(),
           Everything_GetTotFileResults(), Everything_GetTotFolderResults());
    for (DWORD i = 0; i < Everything_GetNumResults(); i++) {
        char path[4096];
        Everything_GetResultFullPathNameA(i, path, sizeof path);
        LARGE_INTEGER size;
        FILETIME modified;
        Everything_GetResultSize(i, &size);
        Everything_GetResultDateModified(i, &modified);
        FILETIME recent, created, accessed;
        Everything_GetResultDateRecentlyChanged(i, &recent);
        Everything_GetResultDateCreated(i, &created);
        Everything_GetResultDateAccessed(i, &accessed);
        /* Columns: kind, full path, name, size, modified (high:low), extension, then as 64-bit FILETIMEs recently
           changed, created, accessed and modified, then the attributes. */
        printf("%s\t%s\t%s\t%lld\t%u:%u\t%s\t%llu\t%llu\t%llu\t%llu\t%u\n", Everything_IsFolderResult(i) ? "D" : "F",
               path, Everything_GetResultFileNameA(i), (long long)size.QuadPart, modified.dwHighDateTime,
               modified.dwLowDateTime, Everything_GetResultExtensionA(i),
               (unsigned long long)recent.dwHighDateTime << 32 | recent.dwLowDateTime,
               (unsigned long long)created.dwHighDateTime << 32 | created.dwLowDateTime,
               (unsigned long long)accessed.dwHighDateTime << 32 | accessed.dwLowDateTime,
               (unsigned long long)modified.dwHighDateTime << 32 | modified.dwLowDateTime,
               Everything_GetResultAttributes(i));
    }
    Everything_CleanUp();
    return 0;
}
