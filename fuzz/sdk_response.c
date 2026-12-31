/* Fuzzes how libEverything reads the service's answer to a search: the bytes are what a service (or anything that
   listens on the socket) sends back. The library is compiled into the harness with its connection replaced by one end
   of a socket pair that already holds the answer.
     clang -g -O1 -fsanitize=fuzzer,address,undefined -DEVERYTHING_FUZZ -I../sdk/linux sdk_response.c -o sdk_response
   Seeds are made by `sh make-corpus.sh` (a real answer from the installed service, when there is one). */
#include "../sdk/linux/Everything.c"

#include <sys/socket.h>

static const uint8_t *answer;
static size_t answer_len;
static int service_end = -1;

int everything_fuzz_connect(void) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) < 0) return -1;
    /* The library writes its request and then reads the answer; the request goes into the buffer unread, the answer
       is already waiting. Everything in the 64 KiB socket buffer: the harness takes at most that. */
    uint8_t head[4] = {answer_len & 255, (answer_len >> 8) & 255, (answer_len >> 16) & 255, (answer_len >> 24) & 255};
    if (write(pair[1], head, 4) != 4 || (answer_len && write(pair[1], answer, answer_len) != (ssize_t)answer_len)) {
        close(pair[0]);
        close(pair[1]);
        return -1;
    }
    /* Only the writing half is closed: with the whole end closed the library's own request fails and the answer is
       never read. */
    shutdown(pair[1], SHUT_WR);
    if (service_end >= 0) close(service_end);
    service_end = pair[1];
    return pair[0];
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > 60000) return 0;
    answer = data;
    answer_len = size;
    Everything_Reset();
    Everything_SetSearchA("x");
    Everything_SetMax(100);
    Everything_SetRequestFlags(0xffff & ~(EVERYTHING_REQUEST_RUN_COUNT | EVERYTHING_REQUEST_DATE_RUN));
    /* The rows read are looked at even when the query fails: the one answer has nothing for the requests after it. */
    Everything_QueryA(TRUE);
    {
        DWORD n = Everything_GetNumResults();
        for (DWORD i = 0; i < n && i < 100; i++) {
            (void)Everything_GetResultFileNameA(i);
            (void)Everything_GetResultPathA(i);
            (void)Everything_GetResultExtensionA(i);
            (void)Everything_IsFolderResult(i);
            (void)Everything_GetResultHighlightedFullPathAndFileNameW(i);
        }
    }
    Everything_Reset();
    /* The same bytes as the answer to a request for numbers, and as a name with the search that found it. */
    uint64_t numbers[MAX_NUMBERS];
    (void)read_numbers(data, size, numbers, MAX_NUMBERS);
    if (size && size < 2000) {
        size_t cut = data[0] % size;
        char *name = dupn((const char *)data + 1, cut ? cut - 1 : 0), *words = dupn((const char *)data + cut, size - cut);
        if (name && words) free(highlighted(name, words, data[0] & 1));
        free(name);
        free(words);
    }
    return 0;
}
