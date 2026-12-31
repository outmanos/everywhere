/* Exercises the setters, getters and the results the way the SDK documents them. Exit 0 and "ok" when all hold. */
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>
#include "Everything.h"

static int failures;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            fprintf(stderr, "line %d: %s\n", __LINE__, #cond);            \
            failures++;                                                   \
        }                                                                 \
    } while (0)

int main(void) {
    /* The library leaves the caller's locale as it is. */
    char *locale_before = strdup(setlocale(LC_CTYPE, NULL));
    /* Defaults, and what a setter changes. */
    Everything_Reset();
    CHECK(!Everything_GetMatchPath() && !Everything_GetMatchCase() && !Everything_GetMatchWholeWord() && !Everything_GetRegex());
    CHECK(Everything_GetMax() == 0xffffffffu && Everything_GetOffset() == 0);
    CHECK(Everything_GetSort() == EVERYTHING_SORT_NAME_ASCENDING);
    CHECK(Everything_GetRequestFlags() == (EVERYTHING_REQUEST_FILE_NAME | EVERYTHING_REQUEST_PATH));
    CHECK(Everything_GetReplyID() == 0 && Everything_GetReplyWindow() == NULL);
    Everything_SetMatchPath(TRUE);
    Everything_SetMatchCase(TRUE);
    Everything_SetMatchWholeWord(TRUE);
    Everything_SetRegex(TRUE);
    Everything_SetMax(7);
    Everything_SetOffset(3);
    Everything_SetReplyID(42);
    Everything_SetReplyWindow((HWND)&failures);
    Everything_SetSort(EVERYTHING_SORT_SIZE_DESCENDING);
    Everything_SetRequestFlags(EVERYTHING_REQUEST_SIZE);
    CHECK(Everything_GetMatchPath() && Everything_GetMatchCase() && Everything_GetMatchWholeWord() && Everything_GetRegex());
    CHECK(Everything_GetMax() == 7 && Everything_GetOffset() == 3 && Everything_GetReplyID() == 42);
    CHECK(Everything_GetReplyWindow() == (HWND)&failures);
    CHECK(Everything_GetSort() == EVERYTHING_SORT_SIZE_DESCENDING && Everything_GetRequestFlags() == EVERYTHING_REQUEST_SIZE);
    Everything_Reset();
    CHECK(!Everything_GetMatchPath() && Everything_GetMax() == 0xffffffffu && Everything_GetReplyID() == 0);
    Everything_SetSearchA("abc \xc3\xa4");
    CHECK(strcmp(Everything_GetSearchA(), "abc \xc3\xa4") == 0);
    Everything_SetSearchW(L"wä");
    CHECK(strcmp(Everything_GetSearchA(), "w\xc3\xa4") == 0);
    CHECK(wcscmp(Everything_GetSearchW(), L"wä") == 0);
    /* The wide search stays valid until the search is set again; what is not UTF-8 becomes U+FFFD. */
    LPCWSTR kept_search = Everything_GetSearchW();
    CHECK(Everything_GetSearchW() == kept_search && wcscmp(kept_search, L"wä") == 0);
    Everything_SetSearchA("a\xff\xc3" "b\xe2\x82\xac\xf0\x9f\x98\x80\xed\xa0\x80");
    CHECK(wcscmp(Everything_GetSearchW(), L"a\xfffd\xfffd" L"b\x20ac\x1f600\xfffd") == 0);
    Everything_SetSearchW(L"\x20ac\x1f600");
    CHECK(strcmp(Everything_GetSearchA(), "\xe2\x82\xac\xf0\x9f\x98\x80") == 0);
    CHECK(!Everything_IsQueryReply(0, 0, 0, 0));

    /* The service. */
    CHECK(Everything_GetMajorVersion() >= 1 && Everything_GetTargetMachine() == EVERYTHING_TARGET_MACHINE_X64);
    CHECK(Everything_GetMinorVersion() < 100 && Everything_GetRevision() < 100 && Everything_GetBuildNumber() < 100000);
    CHECK(Everything_IsAdmin() == (geteuid() == 0));
    CHECK(!Everything_IsAppData());
    CHECK(Everything_IsDBLoaded());

    /* Results: folders, then their parts. */
    Everything_Reset();
    Everything_SetSearchA("folder: path:crates/es");
    Everything_SetMatchPath(FALSE);
    Everything_SetRequestFlags(EVERYTHING_REQUEST_FILE_NAME | EVERYTHING_REQUEST_PATH | EVERYTHING_REQUEST_ATTRIBUTES);
    Everything_SetSort(EVERYTHING_SORT_PATH_ASCENDING);
    CHECK(Everything_QueryW(TRUE));
    CHECK(Everything_GetLastError() == EVERYTHING_OK);
    DWORD n = Everything_GetNumResults();
    CHECK(n >= 2 && Everything_GetTotResults() == n);
    CHECK(Everything_GetNumFolderResults() == n && Everything_GetNumFileResults() == 0);
    CHECK(Everything_GetTotFolderResults() == n && Everything_GetTotFileResults() == 0);
    CHECK(Everything_GetResultListSort() == EVERYTHING_SORT_PATH_ASCENDING);
    CHECK(Everything_GetResultListRequestFlags() == (EVERYTHING_REQUEST_FILE_NAME | EVERYTHING_REQUEST_PATH | EVERYTHING_REQUEST_ATTRIBUTES));
    char full[4096];
    for (DWORD i = 0; i < n && i < 50; i++) {
        CHECK(Everything_IsFolderResult(i) && !Everything_IsFileResult(i) && !Everything_IsVolumeResult(i));
        CHECK(Everything_GetResultAttributes(i) & 0x10);
        Everything_GetResultFullPathNameA(i, full, sizeof full);
        char want[4096];
        snprintf(want, sizeof want, "%s/%s", Everything_GetResultPathA(i), Everything_GetResultFileNameA(i));
        CHECK(strcmp(full, want) == 0);
        wchar_t wide[4096];
        CHECK(Everything_GetResultFullPathNameW(i, wide, 4096) == wcslen(wide));
        /* Each wide string stays valid while others are asked for, until the next query (as in the SDK). */
        LPCWSTR wname = Everything_GetResultFileNameW(i), wpath = Everything_GetResultPathW(i);
        LPCWSTR wext = Everything_GetResultExtensionW(i);
        CHECK(wname && wpath && wext && Everything_GetResultFileNameW(i) == wname);
        wchar_t joined[4096];
        swprintf(joined, 4096, L"%ls/%ls", wpath, wname);
        CHECK(wcscmp(joined, wide) == 0);
        FILETIME t;
        CHECK(Everything_GetResultDateCreated(i, &t) && Everything_GetResultDateAccessed(i, &t) &&
              Everything_GetResultDateRecentlyChanged(i, &t) && Everything_GetResultDateModified(i, &t));
        CHECK(t.dwHighDateTime > 0);
        LARGE_INTEGER size;
        CHECK(Everything_GetResultSize(i, &size));
    }
    /* A buffer that is too small is cut, and a length alone is given for no buffer. */
    char small[8];
    DWORD full_len = Everything_GetResultFullPathNameA(0, NULL, 0);
    CHECK(full_len > 7 && Everything_GetResultFullPathNameA(0, small, sizeof small) == 7 && strlen(small) == 7);
    /* A wrong index is an error the caller can read. */
    CHECK(Everything_GetResultFileNameA(n) == NULL && Everything_GetLastError() == EVERYTHING_ERROR_INVALIDINDEX);
    CHECK(!Everything_GetResultDateModified(n + 5, NULL));
    CHECK(!Everything_IsFolderResult(n));
    /* Sorted by path afterwards: folder, then name. */
    Everything_SortResultsByPath();
    for (DWORD i = 1; i < n && i < 50; i++) {
        int c = strcmp(Everything_GetResultPathA(i - 1), Everything_GetResultPathA(i));
        CHECK(c < 0 || (c == 0 && strcmp(Everything_GetResultFileNameA(i - 1), Everything_GetResultFileNameA(i)) <= 0));
    }
    /* Files: an extension is cut from the name, and a folder has none. */
    Everything_Reset();
    Everything_SetSearchA("file: path:crates/es/src ext:rs");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumFileResults() >= 2 && Everything_GetNumFolderResults() == 0);
    CHECK(strcmp(Everything_GetResultExtensionA(0), "rs") == 0 && Everything_IsFileResult(0));
    for (DWORD i = 0; i < Everything_GetNumResults(); i++) CHECK(!(Everything_GetResultAttributes(i) & 0x10));
    /* Match path: a word that is in the folders' names but in no file's name finds the files only with it. */
    Everything_SetSearchA("file: ext:rs crates path:crates/es/src");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() == 0);
    Everything_SetMatchPath(TRUE);
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() >= 2);
    Everything_SetMatchPath(FALSE);
    /* Case: matching a name's case or not. */
    Everything_Reset();
    Everything_SetSearchA("MAIN.RS path:crates/es/src");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() >= 1);
    Everything_SetMatchCase(TRUE);
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() == 0);
    Everything_SetMatchCase(FALSE);
    Everything_SetRegex(TRUE);
    Everything_SetSearchA("^main\\.rs$");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() >= 1);
    for (DWORD i = 0; i < Everything_GetNumResults() && i < 20; i++) CHECK(strcmp(Everything_GetResultFileNameA(i), "main.rs") == 0);
    Everything_SetRegex(FALSE);
    /* Whole word: part of a word matches only without it, the whole word with it. */
    Everything_SetSearchA("mai path:crates/es/src ext:rs");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() >= 1);
    Everything_SetMatchWholeWord(TRUE);
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() == 0);
    Everything_SetSearchA("main path:crates/es/src ext:rs");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() >= 1);
    for (DWORD i = 0; i < Everything_GetNumResults() && i < 20; i++) CHECK(strcmp(Everything_GetResultFileNameA(i), "main.rs") == 0);
    Everything_SetMatchWholeWord(FALSE);
    /* What was not requested before the query is refused, and says so. */
    FILETIME ran;
    CHECK(Everything_GetResultHighlightedFileNameA(0) == NULL && Everything_GetLastError() == EVERYTHING_ERROR_INVALIDREQUEST);
    CHECK(Everything_GetResultFileListFileNameW(0) == NULL && !Everything_GetResultDateRun(0, &ran) && Everything_GetResultRunCount(0) == 0);
    /* Highlighted: only the name when the search is of names, the folders too when it looks at paths. */
    Everything_Reset();
    Everything_SetRequestFlags(EVERYTHING_REQUEST_HIGHLIGHTED_FILE_NAME | EVERYTHING_REQUEST_HIGHLIGHTED_PATH |
                               EVERYTHING_REQUEST_HIGHLIGHTED_FULL_PATH_AND_FILE_NAME | EVERYTHING_REQUEST_FILE_LIST_FILE_NAME);
    Everything_SetSearchA("MAIN rs !zzz ext:rs parent-name:src");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() >= 1);
    for (DWORD i = 0; i < Everything_GetNumResults() && i < 20; i++) {
        if (strcmp(Everything_GetResultFileNameA(i), "main.rs") || strchr(Everything_GetResultPathA(i), '*')) continue;
        LPCSTR name = Everything_GetResultHighlightedFileNameA(i);
        CHECK(strcmp(name, "*main*.*rs*") == 0 && Everything_GetResultHighlightedFileNameA(i) == name);
        CHECK(wcscmp(Everything_GetResultHighlightedFileNameW(i), L"*main*.*rs*") == 0);
        CHECK(strcmp(Everything_GetResultHighlightedPathA(i), Everything_GetResultPathA(i)) == 0);
        snprintf(full, sizeof full, "%s/*main*.*rs*", Everything_GetResultPathA(i));
        CHECK(strcmp(Everything_GetResultHighlightedFullPathAndFileNameA(i), full) == 0);
        CHECK(strcmp(Everything_GetResultFileListFileNameA(i), "") == 0 && *Everything_GetResultFileListFileNameW(i) == 0);
    }
    Everything_SetMatchPath(TRUE);
    Everything_SetSearchA("crates main.rs path:crates/es/src");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() >= 1);
    Everything_SetSearchA("changed afterwards"); /* the results keep the search they were made with */
    CHECK(strcmp(Everything_GetResultHighlightedFileNameA(0), "*main.rs*") == 0);
    CHECK(strstr(Everything_GetResultHighlightedPathA(0), "/*crates*/es/src") != NULL);
    CHECK(strstr(Everything_GetResultHighlightedFullPathAndFileNameA(0), "/*crates*/es/src/*main.rs*") != NULL);
    CHECK(wcsstr(Everything_GetResultHighlightedPathW(0), L"/*crates*/es/src") != NULL);
    CHECK(wcsstr(Everything_GetResultHighlightedFullPathAndFileNameW(0), L"/*crates*/es/src/*main.rs*") != NULL);
    /* The case counts when the search is matched by case; a regular expression marks nothing. */
    Everything_SetMatchPath(FALSE);
    Everything_SetMatchCase(TRUE);
    Everything_SetSearchA("main.rs|MAIN main parent-name:src");
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() >= 1);
    CHECK(strcmp(Everything_GetResultHighlightedFileNameA(0), "*main*.rs") == 0);
    Everything_SetMatchCase(FALSE);
    Everything_SetRegex(TRUE);
    Everything_SetSearchA("main");
    Everything_SetMax(1);
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() == 1);
    CHECK(strcmp(Everything_GetResultHighlightedFileNameA(0), Everything_GetResultFileNameA(0)) == 0);
    /* The run history is by full path. */
    CHECK(Everything_GetRunCountFromFileNameA("main.rs") == 0 && Everything_GetLastError() == EVERYTHING_ERROR_INVALIDPARAMETER);
    CHECK(!Everything_SetRunCountFromFileNameA(NULL, 1) && Everything_IncRunCountFromFileNameW(NULL) == 0);
    CHECK(Everything_GetRunCountFromFileNameA("/no such folder/no such file") == 0 && Everything_GetLastError() == EVERYTHING_OK);
    /* The most results: none shows only the total. */
    Everything_Reset();
    Everything_SetSearchA("ext:rs path:crates/es/src");
    Everything_SetMax(0);
    CHECK(Everything_QueryA(TRUE) && Everything_GetNumResults() == 0 && Everything_GetTotResults() >= 2);
    CHECK(Everything_GetTotFolderResults() == 0 && Everything_GetTotFileResults() == Everything_GetTotResults());
    Everything_CleanUp();
    /* Clean up lets go of the results and the search. */
    CHECK(Everything_GetNumResults() == 0 && Everything_GetTotResults() == 0 && Everything_GetTotFolderResults() == 0);
    CHECK(strcmp(Everything_GetSearchA(), "") == 0 && Everything_GetResultFileNameA(0) == NULL);
    CHECK(strcmp(setlocale(LC_CTYPE, NULL), locale_before) == 0);
    free(locale_before);
    if (failures) return 1;
    puts("ok");
    return 0;
}
