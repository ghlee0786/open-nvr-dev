// 무결성 시험(PRD R1.2 · R17.1): 모듈 바이너리 사본을 따로 올려 .hmac 기준값이 맞을 때 · 틀릴 때 · 없을 때를 본다.
// 사본은 이름을 바꿔 TempDir 에 두므로 이 프로세스에 이미 올라온 kcrypto 와 상태가 섞이지 않는다.
#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <kcrypto/kcrypto.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace {

fs::path loadedModulePath() {
#ifdef _WIN32
  HMODULE h = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&kc_init), &h))
    return {};
  wchar_t buf[4096];
  const DWORD n = GetModuleFileNameW(h, buf, 4096);
  return n == 0 ? fs::path() : fs::path(std::wstring(buf, n));
#else
  Dl_info info{};
  if (dladdr(reinterpret_cast<void*>(&kc_init), &info) == 0) return {};
  return fs::path(info.dli_fname);
#endif
}

struct Module {
  void* handle = nullptr;
  kc_rc (*init)() = nullptr;
  kc_state (*state)() = nullptr;
  const char* (*lastError)() = nullptr;
  size_t (*report)(kc_selftest_item*, size_t) = nullptr;

  explicit Module(const fs::path& p) {
#ifdef _WIN32
    handle = LoadLibraryW(p.c_str());
    auto sym = [&](const char* n) { return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), n)); };
#else
    handle = dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL);
    auto sym = [&](const char* n) { return dlsym(handle, n); };
#endif
    if (handle == nullptr) return;
    init = reinterpret_cast<kc_rc (*)()>(sym("kc_init"));
    state = reinterpret_cast<kc_state (*)()>(sym("kc_get_state"));
    lastError = reinterpret_cast<const char* (*)()>(sym("kc_last_error"));
    report = reinterpret_cast<size_t (*)(kc_selftest_item*, size_t)>(sym("kc_selftest_report"));
  }
  // 자가시험 결과 표의 마지막 항목(무결성 시험) 결과.
  int integrityResult() const {
    kc_selftest_item items[32];
    const size_t n = report(items, 32);
    return n > 0 && n <= 32 ? items[n - 1].result : -2;
  }
  ~Module() {
#ifdef _WIN32
    if (handle) FreeLibrary(static_cast<HMODULE>(handle));
#else
    if (handle) dlclose(handle);
#endif
  }
  Module(const Module&) = delete;
  Module& operator=(const Module&) = delete;
};

class Integrity : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    src_ = loadedModulePath();
    ASSERT_FALSE(src_.empty());
    static std::atomic<int> seq{0};
    dir_ = fs::path(::testing::TempDir()) /
           ("kcrypto_integrity_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" +
            ::testing::UnitTest::GetInstance()->current_test_info()->name() + "_" + std::to_string(seq++));
    fs::remove_all(dir_);
    fs::create_directories(dir_);
    copy_ = dir_ / ("kcrypto_copy" + src_.extension().string());
    fs::copy_file(src_, copy_);
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }
  fs::path hmacOf(const fs::path& p) {
    fs::path h = p;
    h += ".hmac";
    return h;
  }

  fs::path src_, dir_, copy_;
};

}  // namespace

// 빌드 후 단계가 모듈 옆에 기준값을 두었고, 지금 올라온 모듈이 그 값과 맞는다(경고 없음).
TEST_F(Integrity, BuildRecordedHmacMatchesLoadedModule) {
  std::ifstream f(hmacOf(src_));
  std::string hex;
  ASSERT_TRUE(static_cast<bool>(f >> hex)) << hmacOf(src_).string();
  EXPECT_EQ(hex.size(), 64u);
  EXPECT_STREQ(kc_last_error(), "");
}

TEST_F(Integrity, CopyWithSameHmacPasses) {
  fs::copy_file(hmacOf(src_), hmacOf(copy_));
  Module m(copy_);
  ASSERT_NE(m.init, nullptr);
  EXPECT_EQ(m.init(), KC_OK);
  EXPECT_EQ(m.state(), KC_STATE_APPROVED);
  EXPECT_STREQ(m.lastError(), "");
  EXPECT_EQ(m.integrityResult(), 1);
}

// 모듈 파일 사본의 1바이트를 바꾸면(기준값은 원본 것) 무결성 시험이 잡는다: STRICT 는 ERROR, 개발 빌드는 경고.
// 바꾸는 곳은 형상 식별 문자열("approved-only")의 한 글자라 모듈은 그대로 올라온다.
TEST_F(Integrity, TamperedModuleByteIsDetected) {
  fs::copy_file(hmacOf(src_), hmacOf(copy_));
  {
    std::fstream f(copy_, std::ios::in | std::ios::out | std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const size_t at = bytes.find("approved-only");
    f.clear();  // 끝까지 읽어 선 eofbit 를 지워야 쓸 수 있다
    if (at != std::string::npos) {
      f.seekp(static_cast<std::streamoff>(at));
      f.put('A');
    } else {
      // GCC 는 짧은 문자열 상수를 즉값 명령으로 조립해 파일에 한 덩어리로 남기지 않을 수 있다 —
      // 그때는 파일 끝에 1바이트를 덧붙인다(로더는 무시하고 무결성 값은 달라진다).
      f.seekp(0, std::ios::end);
      f.put('A');
    }
    ASSERT_TRUE(f.good());
  }
  Module m(copy_);
  ASSERT_NE(m.init, nullptr);
#ifdef KC_STRICT_INTEGRITY
  EXPECT_EQ(m.init(), KC_ERR_SELFTEST);
  EXPECT_EQ(m.state(), KC_STATE_ERROR);
#else
  EXPECT_EQ(m.init(), KC_OK);  // 개발 빌드는 경고만
  EXPECT_EQ(m.state(), KC_STATE_APPROVED);
#endif
  EXPECT_NE(std::string(m.lastError()).find("무결성"), std::string::npos) << m.lastError();
  EXPECT_EQ(m.integrityResult(), 0);
}

TEST_F(Integrity, TamperedOrMissingHmacIsDetected) {
  for (const bool missing : {false, true}) {
    if (!missing) {
      std::ifstream in(hmacOf(src_));
      std::string hex;
      in >> hex;
      hex[10] = hex[10] == '0' ? '1' : '0';
      std::ofstream(hmacOf(copy_)) << hex << '\n';
    } else {
      fs::remove(hmacOf(copy_));
    }
    Module m(copy_);
    ASSERT_NE(m.init, nullptr);
#ifdef KC_STRICT_INTEGRITY
    EXPECT_EQ(m.init(), KC_ERR_SELFTEST);
    EXPECT_EQ(m.state(), KC_STATE_ERROR);
#else
    EXPECT_EQ(m.init(), KC_OK);  // 개발 빌드는 경고만
    EXPECT_EQ(m.state(), KC_STATE_APPROVED);
#endif
    EXPECT_NE(std::string(m.lastError()).find("무결성"), std::string::npos) << m.lastError();
    EXPECT_EQ(m.integrityResult(), 0);
  }
}
