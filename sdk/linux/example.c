/* An example of the SDK: prints the size and full path of everything a search finds, then how many there are.
     cc example.c -lEverything -o example && ./example 'ext:pdf report' */
#include <stdio.h>
#include <Everything.h>

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: example <search>\n");
        return 2;
    }
    Everything_SetSearchA(argv[1]);
    Everything_SetRequestFlags(EVERYTHING_REQUEST_FULL_PATH_AND_FILE_NAME | EVERYTHING_REQUEST_SIZE);
    Everything_SetSort(EVERYTHING_SORT_PATH_ASCENDING);
    if (!Everything_QueryA(TRUE)) {
        fprintf(stderr, "the search failed (error %u); is the Everywhere service running?\n", Everything_GetLastError());
        return 1;
    }
    for (DWORD i = 0; i < Everything_GetNumResults(); i++) {
        char path[4096];
        LARGE_INTEGER size = {.QuadPart = 0};
        Everything_GetResultFullPathNameA(i, path, sizeof path);
        if (Everything_IsFileResult(i)) Everything_GetResultSize(i, &size);
        printf("%lld %s\n", (long long)size.QuadPart, path);
    }
    printf("%u results\n", Everything_GetTotResults());
    Everything_CleanUp();
    return 0;
}
