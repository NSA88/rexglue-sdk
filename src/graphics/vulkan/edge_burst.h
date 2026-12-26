// Local measurement only. Explicit trigger, guest pixels only, one bounded burst.
#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

namespace rex::graphics::vulkan {
class EdgeBurst {
 public:
  static constexpr uint32_t kWidth = 768, kHeight = 512, kCount = 24;
  struct Header {
    uint64_t frame;
    uint32_t width, height, x, y, full_width, full_height;
  };
  static_assert(sizeof(Header) == 32);
  static constexpr uint32_t kStride = sizeof(Header) + kWidth * kHeight * 4;

  void Configure() {
    const DWORD n = GetEnvironmentVariableW(L"FABLE_EDGE_LOG", path_, 1024);
    ready_ = n >= 4 && n < 1024 && (path_[0] == L'D' || path_[0] == L'd') &&
             path_[1] == L':' && path_[2] == L'\\';
  }

  void Close() {
    if (data_) UnmapViewOfFile(data_);
    data_ = nullptr;
    ready_ = false;
  }

  template<class Image, class Presenter>
  void OnFrame(Presenter& presenter, uint64_t frame) {
    if (!ready_) return;
    DWORD pid = 0;
    const HWND focused = GetForegroundWindow();
    if (focused) GetWindowThreadProcessId(focused, &pid);
    if (pid != GetCurrentProcessId()) {
      if (data_) Close();
      return;
    }
    if (!data_) {
      if (!(GetAsyncKeyState(VK_END) & 0x8000)) return;
      if (!Start()) return;
    }
    Image image{};
    if (!presenter.CaptureGuestOutput(image) || !Store(image, frame) || count_ == kCount) {
      Close();
    }
  }

  bool Start() {
    if (!ready_ || data_) return false;
    ready_ = false;
    HANDLE file = CreateFileW(path_, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, kStride * kCount, nullptr);
    CloseHandle(file);
    if (!mapping) return false;
    data_ = static_cast<uint8_t*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0));
    CloseHandle(mapping);
    count_ = 0;
    ready_ = data_ != nullptr;
    return ready_;
  }

  template<class Image>
  bool Store(const Image& image, uint64_t frame) {
    if (!data_ || count_ >= kCount || !image.width || !image.height ||
        image.stride < size_t(image.width) * 4 || image.data.size() < size_t(image.width) * 4 ||
        image.height - 1 > (image.data.size() - size_t(image.width) * 4) / image.stride) {
      return false;
    }
    const uint32_t w = image.width < kWidth ? image.width : kWidth;
    const uint32_t h = image.height < kHeight ? image.height : kHeight;
    const Header head{frame, w, h, (image.width - w) / 2, (image.height - h) / 2,
                      image.width, image.height};
    uint8_t* dst = data_ + size_t(count_) * kStride;
    for (uint32_t row = 0; row < h; ++row) {
      std::memcpy(dst + sizeof(Header) + size_t(row) * w * 4,
                  image.data.data() + size_t(head.y + row) * image.stride + head.x * 4, w * 4);
    }
    std::memcpy(dst, &head, sizeof(head));
    ++count_;
    return true;
  }

 private:
  wchar_t path_[1024]{};
  bool ready_ = false;
  uint8_t* data_ = nullptr;
  uint32_t count_ = 0;
};
}  // namespace rex::graphics::vulkan
