/* Everything SDK functions for Linux, over the Everywhere service's socket.
 *
 * Written from the documented function list. The functions run the search in the service as the account that calls
 * them, so a program sees only what that account may see. The window-message functions of the Windows SDK
 * (SetReplyWindow, IsQueryReply) are kept so programs compile; the reply is always waited for, so they do nothing. */
#ifndef EVERYTHING_H
#define EVERYTHING_H

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t DWORD;
typedef int BOOL;
typedef void *HWND;
typedef const char *LPCSTR;
typedef const wchar_t *LPCWSTR;
typedef char *LPSTR;
typedef wchar_t *LPWSTR;
typedef struct {
    uint32_t dwLowDateTime;
    uint32_t dwHighDateTime;
} FILETIME;
typedef union {
    struct {
        uint32_t LowPart;
        int32_t HighPart;
    } u;
    int64_t QuadPart;
} LARGE_INTEGER;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

#define EVERYTHING_OK 0
#define EVERYTHING_ERROR_MEMORY 1
#define EVERYTHING_ERROR_IPC 2
#define EVERYTHING_ERROR_REGISTERCLASSEX 3
#define EVERYTHING_ERROR_CREATEWINDOW 4
#define EVERYTHING_ERROR_CREATETHREAD 5
#define EVERYTHING_ERROR_INVALIDINDEX 6
#define EVERYTHING_ERROR_INVALIDCALL 7
#define EVERYTHING_ERROR_INVALIDREQUEST 8
#define EVERYTHING_ERROR_INVALIDPARAMETER 9

#define EVERYTHING_SORT_NAME_ASCENDING 1
#define EVERYTHING_SORT_NAME_DESCENDING 2
#define EVERYTHING_SORT_PATH_ASCENDING 3
#define EVERYTHING_SORT_PATH_DESCENDING 4
#define EVERYTHING_SORT_SIZE_ASCENDING 5
#define EVERYTHING_SORT_SIZE_DESCENDING 6
#define EVERYTHING_SORT_EXTENSION_ASCENDING 7
#define EVERYTHING_SORT_EXTENSION_DESCENDING 8
#define EVERYTHING_SORT_TYPE_NAME_ASCENDING 9
#define EVERYTHING_SORT_TYPE_NAME_DESCENDING 10
#define EVERYTHING_SORT_DATE_CREATED_ASCENDING 11
#define EVERYTHING_SORT_DATE_CREATED_DESCENDING 12
#define EVERYTHING_SORT_DATE_MODIFIED_ASCENDING 13
#define EVERYTHING_SORT_DATE_MODIFIED_DESCENDING 14
#define EVERYTHING_SORT_ATTRIBUTES_ASCENDING 15
#define EVERYTHING_SORT_ATTRIBUTES_DESCENDING 16
#define EVERYTHING_SORT_FILE_LIST_FILENAME_ASCENDING 17
#define EVERYTHING_SORT_FILE_LIST_FILENAME_DESCENDING 18
#define EVERYTHING_SORT_RUN_COUNT_ASCENDING 19
#define EVERYTHING_SORT_RUN_COUNT_DESCENDING 20
#define EVERYTHING_SORT_DATE_RECENTLY_CHANGED_ASCENDING 21
#define EVERYTHING_SORT_DATE_RECENTLY_CHANGED_DESCENDING 22
#define EVERYTHING_SORT_DATE_ACCESSED_ASCENDING 23
#define EVERYTHING_SORT_DATE_ACCESSED_DESCENDING 24
#define EVERYTHING_SORT_DATE_RUN_ASCENDING 25
#define EVERYTHING_SORT_DATE_RUN_DESCENDING 26

#define EVERYTHING_REQUEST_FILE_NAME 0x00000001
#define EVERYTHING_REQUEST_PATH 0x00000002
#define EVERYTHING_REQUEST_FULL_PATH_AND_FILE_NAME 0x00000004
#define EVERYTHING_REQUEST_EXTENSION 0x00000008
#define EVERYTHING_REQUEST_SIZE 0x00000010
#define EVERYTHING_REQUEST_DATE_CREATED 0x00000020
#define EVERYTHING_REQUEST_DATE_MODIFIED 0x00000040
#define EVERYTHING_REQUEST_DATE_ACCESSED 0x00000080
#define EVERYTHING_REQUEST_ATTRIBUTES 0x00000100
#define EVERYTHING_REQUEST_FILE_LIST_FILE_NAME 0x00000200
#define EVERYTHING_REQUEST_RUN_COUNT 0x00000400
#define EVERYTHING_REQUEST_DATE_RUN 0x00000800
#define EVERYTHING_REQUEST_DATE_RECENTLY_CHANGED 0x00001000
#define EVERYTHING_REQUEST_HIGHLIGHTED_FILE_NAME 0x00002000
#define EVERYTHING_REQUEST_HIGHLIGHTED_PATH 0x00004000
#define EVERYTHING_REQUEST_HIGHLIGHTED_FULL_PATH_AND_FILE_NAME 0x00008000

#define EVERYTHING_TARGET_MACHINE_X86 1
#define EVERYTHING_TARGET_MACHINE_X64 2
#define EVERYTHING_TARGET_MACHINE_ARM 3

/* The search. */
void Everything_SetSearchW(LPCWSTR text);
void Everything_SetSearchA(LPCSTR text);
void Everything_SetMatchPath(BOOL enable);
void Everything_SetMatchCase(BOOL enable);
void Everything_SetMatchWholeWord(BOOL enable);
void Everything_SetRegex(BOOL enable);
void Everything_SetMax(DWORD max);
void Everything_SetOffset(DWORD offset);
void Everything_SetReplyWindow(HWND window);
void Everything_SetReplyID(DWORD id);
void Everything_SetSort(DWORD sort);
void Everything_SetRequestFlags(DWORD flags);
BOOL Everything_GetMatchPath(void);
BOOL Everything_GetMatchCase(void);
BOOL Everything_GetMatchWholeWord(void);
BOOL Everything_GetRegex(void);
DWORD Everything_GetMax(void);
DWORD Everything_GetOffset(void);
LPCSTR Everything_GetSearchA(void);
LPCWSTR Everything_GetSearchW(void);
DWORD Everything_GetLastError(void);
HWND Everything_GetReplyWindow(void);
DWORD Everything_GetReplyID(void);
DWORD Everything_GetSort(void);
DWORD Everything_GetRequestFlags(void);

BOOL Everything_QueryA(BOOL wait);
BOOL Everything_QueryW(BOOL wait);
BOOL Everything_IsQueryReply(unsigned message, size_t wparam, ptrdiff_t lparam, DWORD id);
void Everything_SortResultsByPath(void);
void Everything_Reset(void);
void Everything_CleanUp(void);

/* The results. */
DWORD Everything_GetNumFileResults(void);
DWORD Everything_GetNumFolderResults(void);
DWORD Everything_GetNumResults(void);
DWORD Everything_GetTotFileResults(void);
DWORD Everything_GetTotFolderResults(void);
DWORD Everything_GetTotResults(void);
BOOL Everything_IsVolumeResult(DWORD index);
BOOL Everything_IsFolderResult(DWORD index);
BOOL Everything_IsFileResult(DWORD index);
LPCWSTR Everything_GetResultFileNameW(DWORD index);
LPCSTR Everything_GetResultFileNameA(DWORD index);
LPCWSTR Everything_GetResultPathW(DWORD index);
LPCSTR Everything_GetResultPathA(DWORD index);
DWORD Everything_GetResultFullPathNameW(DWORD index, LPWSTR buf, DWORD size);
DWORD Everything_GetResultFullPathNameA(DWORD index, LPSTR buf, DWORD size);
LPCWSTR Everything_GetResultExtensionW(DWORD index);
LPCSTR Everything_GetResultExtensionA(DWORD index);
BOOL Everything_GetResultSize(DWORD index, LARGE_INTEGER *size);
BOOL Everything_GetResultDateCreated(DWORD index, FILETIME *date);
BOOL Everything_GetResultDateModified(DWORD index, FILETIME *date);
BOOL Everything_GetResultDateAccessed(DWORD index, FILETIME *date);
BOOL Everything_GetResultDateRecentlyChanged(DWORD index, FILETIME *date);
DWORD Everything_GetResultAttributes(DWORD index);
/* These need their EVERYTHING_REQUEST_ flag set before the query (else EVERYTHING_ERROR_INVALIDREQUEST). In a
 * highlighted string the matched text is between asterisks and an asterisk of the name's own is doubled. The file list
 * name is always empty: the service's results are the machine's files. The date run is 0 for a file never run. */
LPCWSTR Everything_GetResultFileListFileNameW(DWORD index);
LPCSTR Everything_GetResultFileListFileNameA(DWORD index);
DWORD Everything_GetResultRunCount(DWORD index);
BOOL Everything_GetResultDateRun(DWORD index, FILETIME *date);
LPCWSTR Everything_GetResultHighlightedFileNameW(DWORD index);
LPCSTR Everything_GetResultHighlightedFileNameA(DWORD index);
LPCWSTR Everything_GetResultHighlightedPathW(DWORD index);
LPCSTR Everything_GetResultHighlightedPathA(DWORD index);
LPCWSTR Everything_GetResultHighlightedFullPathAndFileNameW(DWORD index);
LPCSTR Everything_GetResultHighlightedFullPathAndFileNameA(DWORD index);
DWORD Everything_GetResultListSort(void);
DWORD Everything_GetResultListRequestFlags(void);

/* The service. */
DWORD Everything_GetMajorVersion(void);
DWORD Everything_GetMinorVersion(void);
DWORD Everything_GetRevision(void);
DWORD Everything_GetBuildNumber(void);
DWORD Everything_GetTargetMachine(void);
BOOL Everything_IsDBLoaded(void);
BOOL Everything_IsAdmin(void);
BOOL Everything_IsAppData(void);
/* Only root may have the service save; a rescan is refused within half a minute of the last one asked for. */
BOOL Everything_SaveDB(void);
BOOL Everything_RebuildDB(void);
BOOL Everything_UpdateAllFolderIndexes(void);
/* Closes the caller's Everywhere window; the service keeps running. FALSE when there is no window. */
BOOL Everything_Exit(void);

/* The caller's own run history. The paths are full paths. The service saves the history by itself. */
DWORD Everything_GetRunCountFromFileNameW(LPCWSTR path);
DWORD Everything_GetRunCountFromFileNameA(LPCSTR path);
BOOL Everything_SetRunCountFromFileNameW(LPCWSTR path, DWORD count);
BOOL Everything_SetRunCountFromFileNameA(LPCSTR path, DWORD count);
DWORD Everything_IncRunCountFromFileNameW(LPCWSTR path);
DWORD Everything_IncRunCountFromFileNameA(LPCSTR path);
BOOL Everything_SaveRunHistory(void);
BOOL Everything_DeleteRunHistory(void);

#ifdef UNICODE
#define Everything_SetSearch Everything_SetSearchW
#define Everything_GetSearch Everything_GetSearchW
#define Everything_Query Everything_QueryW
#define Everything_GetResultFileName Everything_GetResultFileNameW
#define Everything_GetResultPath Everything_GetResultPathW
#define Everything_GetResultFullPathName Everything_GetResultFullPathNameW
#define Everything_GetResultExtension Everything_GetResultExtensionW
#define Everything_GetResultFileListFileName Everything_GetResultFileListFileNameW
#define Everything_GetResultHighlightedFileName Everything_GetResultHighlightedFileNameW
#define Everything_GetResultHighlightedPath Everything_GetResultHighlightedPathW
#define Everything_GetResultHighlightedFullPathAndFileName Everything_GetResultHighlightedFullPathAndFileNameW
#define Everything_GetRunCountFromFileName Everything_GetRunCountFromFileNameW
#define Everything_SetRunCountFromFileName Everything_SetRunCountFromFileNameW
#define Everything_IncRunCountFromFileName Everything_IncRunCountFromFileNameW
#else
#define Everything_SetSearch Everything_SetSearchA
#define Everything_GetSearch Everything_GetSearchA
#define Everything_Query Everything_QueryA
#define Everything_GetResultFileName Everything_GetResultFileNameA
#define Everything_GetResultPath Everything_GetResultPathA
#define Everything_GetResultFullPathName Everything_GetResultFullPathNameA
#define Everything_GetResultExtension Everything_GetResultExtensionA
#define Everything_GetResultFileListFileName Everything_GetResultFileListFileNameA
#define Everything_GetResultHighlightedFileName Everything_GetResultHighlightedFileNameA
#define Everything_GetResultHighlightedPath Everything_GetResultHighlightedPathA
#define Everything_GetResultHighlightedFullPathAndFileName Everything_GetResultHighlightedFullPathAndFileNameA
#define Everything_GetRunCountFromFileName Everything_GetRunCountFromFileNameA
#define Everything_SetRunCountFromFileName Everything_SetRunCountFromFileNameA
#define Everything_IncRunCountFromFileName Everything_IncRunCountFromFileNameA
#endif

#ifdef __cplusplus
}
#endif
#endif
