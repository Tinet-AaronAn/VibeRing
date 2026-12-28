#include "ota_range.h"

#include <assert.h>
#include <initializer_list>
#include <string.h>

using ota::logic::RangeHeaders;

struct Header {
    const char* name;
    const char* value;
};

static bool response(int http, uint32_t offset, uint32_t total,
                     std::initializer_list<Header> headers) {
    RangeHeaders h;
    for (const Header& header : headers) {
        if (!h.field(header.name, strlen(header.name)) ||
            !h.value(header.value, strlen(header.value))) return false;
    }
    return h.accept(http, offset, total);
}

static void statusAndSize() {
    const Header range = {"Content-Range", "bytes 2-9/10"};
    assert(response(200, 0, 10, {}));
    assert(response(200, 0, 10, {{"Content-Length", "10"}}));
    assert(!response(200, 0, 10, {{"Content-Length", "9"}}));
    assert(!response(200, 0, 10, {{"Content-Range", "bytes 0-9/10"}}));
    assert(!response(206, 0, 10, {{"Content-Range", "bytes 0-9/10"}}));
    assert(!response(200, 0, 0, {}));
    assert(!response(206, 10, 10, {{"Content-Range", "bytes 10-9/10"}}));
    assert(!response(206, 11, 10, {{"Content-Range", "bytes 11-9/10"}}));
    assert(!response(206, 2, 10, {}));
    assert(!response(200, 2, 10, {range}));
    assert(!response(416, 2, 10, {range}));
    assert(response(206, 2, 10, {range, {"Content-Length", "8"}}));
    assert(!response(206, 2, 10, {{"Content-Length", "10"}, range}));
    assert(response(206, 9, 10, {{"Content-Range", "bytes 9-9/10"}, {"Content-Length", "1"}}));
    assert(response(200, 0, UINT32_MAX, {{"Content-Length", "4294967295"}}));
    assert(response(206, UINT32_MAX - 1, UINT32_MAX,
                    {{"Content-Range", "bytes 4294967294-4294967294/4294967295"}}));
}

static void malformed() {
    const Header range = {"Content-Range", "bytes 2-9/10"};
    assert(!response(206, 2, 10, {range, {"X-Ignored", ""}, {"content-RANGE", "bytes 2-9/10"}}));
    assert(!response(200, 0, 10, {{"Content-Length", "10"}, {"CONTENT-LENGTH", "10"}}));
    for (const char* bad : {
        "", " ", "bytes", "bytes */10", "bytes 2-9/*", "items 2-9/10", "bytes=2-9/10",
        "bytes 1-9/10", "bytes 2-8/10", "bytes 2-10/10", "bytes 2-9/11", "bytes 9-2/10",
        "bytes +2-9/10", "bytes 2-9", "bytes 2-/10", "bytes 2-9/", "bytes 2 -9/10",
        "bytes 2-9/10x", "bytes 2-9/10,2-9/10", "bytes 2-9/10\r\n",
        "bytes 4294967298-9/10", "bytes 2-4294967305/10", "bytes 2-9/4294967306"
    }) assert(!response(206, 2, 10, {{"Content-Range", bad}}));
    for (const char* bad : {"", "\t", "+10", "-10", "10x", "1 0", "10, 10", "4294967306",
                            "18446744073709551626", "00000000000000000000000000000000000000000000000010"})
        assert(!response(200, 0, 10, {{"Content-Length", bad}}));

    RangeHeaders h;
    assert(h.field("Content-Length", 14));
    assert(!h.value("10\0junk", 7));
    assert(!h.accept(200, 0, 10));
    RangeHeaders incomplete;
    assert(incomplete.field("Content-Range", 13));
    assert(!incomplete.accept(200, 0, 10));
    RangeHeaders orphan;
    assert(!orphan.value("10", 2));
    assert(!orphan.accept(200, 0, 10));
}

static void encodings() {
    const Header range = {"Content-Range", "bytes 2-9/10"};
    const Header chunks = {"Transfer-Encoding", " ChUnKeD\t"};
    const Header plain = {"Content-Encoding", "IDENTITY"};
    assert(response(200, 0, 10, {chunks, plain}));
    assert(response(206, 2, 10, {plain, range, chunks}));
    assert(!response(206, 2, 10, {range, chunks, {"Content-Length", "8"}}));
    assert(!response(200, 0, 10, {chunks, chunks}));
    assert(!response(200, 0, 10, {plain, plain}));
    assert(!response(200, 0, 10, {{"Transfer-Encoding", "gzip, chunked"}}));
    for (const char* bad : {"", "gzip", "br", "identity, gzip", "identityx"})
        assert(!response(206, 2, 10, {{"Content-Encoding", bad}, range}));
}

static void fragments() {
    const char name[] = "CoNtEnT-rAnGe";
    const char value[] = " \tByTeS 123-999/1000\t ";
    for (size_t i = 0; i <= strlen(name); ++i) {
        for (size_t j = 0; j <= strlen(value); ++j) {
            RangeHeaders h;
            assert(h.field(name, i) && h.field(name + i, strlen(name) - i));
            assert(h.value(value, j) && h.value(value + j, strlen(value) - j));
            assert(h.accept(206, 123, 1000));
        }
    }

    RangeHeaders h;
    const Header headers[] = {
        {"CONTENT-length", "\t877 "}, {"X-Empty", ""}, {"coNTent-ENcoding", " iDeNtiTy "},
        {"Content-Range-Extra", "invalid"}, {name, value}
    };
    for (const Header& header : headers) {
        for (const char* p = header.name; *p; ++p) assert(h.field(p, 1));
        assert(h.value("", 0));
        for (const char* p = header.value; *p; ++p) assert(h.value(p, 1));
    }
    assert(h.accept(206, 123, 1000));

    RangeHeaders longHeader;
    char block[256];
    memset(block, 'X', sizeof(block));
    assert(longHeader.field(name, strlen(name)));
    for (int i = 0; i < 16; ++i) assert(longHeader.field(block, sizeof(block)));
    for (int i = 0; i < 32; ++i) assert(longHeader.value(block, sizeof(block)));
    assert(longHeader.field(name, strlen(name)));
    assert(longHeader.value(value, strlen(value)));
    assert(longHeader.accept(206, 123, 1000));
}

int main() {
    statusAndSize();
    malformed();
    encodings();
    fragments();
    return 0;
}
