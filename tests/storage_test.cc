// M2.4 存储适配层的宿主机测试（MemoryStorage 替身 + 故障注入，不依赖 ESP-IDF/SD）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/storage_test.cc main/audio/storage.cc -o /tmp/storage_test
//   /tmp/storage_test

#include "storage.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool cond, const char* what, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL (line %d): %s\n", line, what);
    }
}

#define CHECK(cond) Check((cond), #cond, __LINE__)

void TestNormalRoundTrip() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    CHECK(s.IsMounted());
    CHECK(s.ProbeWritable() == StorageStatus::kOk);

    uint64_t freeb = 0;
    CHECK(s.FreeBytes(&freeb) == StorageStatus::kOk);
    CHECK(freeb == s.capacity_bytes);

    auto f = s.Open("a.wav");
    CHECK(f != nullptr);
    const char payload[] = "hello wav";
    CHECK(f->Write(payload, sizeof(payload) - 1) == sizeof(payload) - 1);
    CHECK(f->Tell() == sizeof(payload) - 1);
    CHECK(f->Size() == sizeof(payload) - 1);
    CHECK(f->Seek(6));
    char buf[4] = {};
    CHECK(f->Read(buf, 3) == 3);
    CHECK(std::memcmp(buf, "wav", 3) == 0);
    CHECK(f->Sync());
    CHECK(f->Close());

    CHECK(s.Exists("a.wav"));
    CHECK(s.Rename("a.wav", "b.wav") == StorageStatus::kOk);
    CHECK(!s.Exists("a.wav") && s.Exists("b.wav"));

    std::vector<uint8_t> raw;
    CHECK(s.ReadFile("b.wav", &raw));
    CHECK(raw.size() == sizeof(payload) - 1);
    CHECK(std::memcmp(raw.data(), payload, raw.size()) == 0);

    CHECK(s.Remove("b.wav") == StorageStatus::kOk);
    CHECK(!s.Exists("b.wav"));
    CHECK(s.Remove("b.wav") == StorageStatus::kNotFound);
}

void TestNoCard() {
    MemoryStorage s;
    s.no_card = true;
    CHECK(s.Mount() == StorageStatus::kNoCard);
    CHECK(!s.IsMounted());
    CHECK(s.Open("x.wav") == nullptr);
}

void TestReadOnly() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    s.read_only = true;
    CHECK(s.ProbeWritable() == StorageStatus::kReadOnly);
    CHECK(s.Open("x.wav") == nullptr);
    CHECK(s.last_status() == StorageStatus::kReadOnly);
}

void TestNoSpace() {
    MemoryStorage s;
    s.capacity_bytes = 8;
    CHECK(s.Mount() == StorageStatus::kOk);
    auto f = s.Open("x.wav");
    CHECK(f != nullptr);
    uint8_t big[16] = {};
    CHECK(f->Write(big, sizeof(big)) == 0);  // 超出容量
    CHECK(s.last_status() == StorageStatus::kNoSpace);
    CHECK(f->Write(big, 8) == 8);  // 正好放下
    CHECK(f->Write(big, 1) == 0);  // 再写即满
    CHECK(s.last_status() == StorageStatus::kNoSpace);
}

void TestCardRemovedAndReinsert() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    auto f = s.Open("x.wav");
    CHECK(f != nullptr);
    s.card_removed = true;
    uint8_t b[4] = {};
    CHECK(f->Write(b, sizeof(b)) == 0);
    CHECK(s.last_status() == StorageStatus::kRemoved);
    CHECK(s.Open("y.wav") == nullptr);
    // 重插
    s.card_removed = false;
    CHECK(s.Open("y.wav") != nullptr);
    CHECK(s.last_status() == StorageStatus::kOk);
}

void TestRenameFailureKeepsFiles() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    auto f = s.Open("keep.wav");
    CHECK(f != nullptr);
    const char p[] = "keep";
    CHECK(f->Write(p, 4) == 4);
    s.fail_rename = true;
    CHECK(s.Rename("keep.wav", "renamed.wav") == StorageStatus::kIoError);
    // 失败不删除已有文件
    CHECK(s.Exists("keep.wav"));
    CHECK(!s.Exists("renamed.wav"));
}

void TestUnmountedAccess() {
    MemoryStorage s;
    CHECK(s.ProbeWritable() == StorageStatus::kNotMounted);
    uint64_t freeb = 0;
    CHECK(s.FreeBytes(&freeb) == StorageStatus::kNotMounted);
    CHECK(s.Open("x.wav") == nullptr);
    CHECK(s.Rename("a", "b") == StorageStatus::kNotMounted);
}

void TestRepeatedMountUnmount() {
    MemoryStorage s;
    for (int i = 0; i < 5; ++i) {
        CHECK(s.Mount() == StorageStatus::kOk);
        CHECK(s.IsMounted());
        CHECK(s.Unmount() == StorageStatus::kOk);
        CHECK(!s.IsMounted());
    }
}

void TestListAndSyncFailure() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    auto a = s.Open("dir/s1.wav.tmp");
    auto b = s.Open("dir/s2.wav.tmp");
    auto c = s.Open("dir/final.wav");
    CHECK(a && b && c);
    auto tmp = s.List("dir/", ".wav.tmp");
    CHECK(tmp.size() == 2);
    auto wav = s.List("dir/", ".wav");
    CHECK(wav.size() == 1);

    s.fail_sync = true;
    auto d = s.Open("dir/s3.wav.tmp");
    CHECK(d != nullptr);
    uint8_t x[2] = {};
    CHECK(d->Write(x, 2) == 2);
    CHECK(d->Sync() == false);
    CHECK(s.last_status() == StorageStatus::kIoError);
}

}  // namespace

int main() {
    TestNormalRoundTrip();
    TestNoCard();
    TestReadOnly();
    TestNoSpace();
    TestCardRemovedAndReinsert();
    TestRenameFailureKeepsFiles();
    TestUnmountedAccess();
    TestRepeatedMountUnmount();
    TestListAndSyncFailure();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
