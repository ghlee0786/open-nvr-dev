#include <kcrypto/detail/bytes.hpp>

namespace kcrypto {

// volatile 포인터로 한 바이트씩 써서 "다시 읽지 않는 버퍼 지우기"를 최적화가 없애지 못하게 한다.
// (Windows 의 SecureZeroMemory 와 같은 방식이고, 모든 플랫폼에서 같은 코드를 쓴다.)
void secureZero(void* p, size_t n) {
  if (p == nullptr) return;
  volatile uint8_t* q = static_cast<volatile uint8_t*>(p);
  while (n-- > 0) *q++ = 0;
}

}  // namespace kcrypto
