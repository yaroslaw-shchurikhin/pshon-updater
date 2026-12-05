#include "pshon/updater/codesign.hpp"

#include <format>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

namespace pshon::updater {

#if defined(__APPLE__)

namespace {

template <typename T>
class cf_ref_t {
 public:
  cf_ref_t() = default;
  explicit cf_ref_t(T ref) : m_ref(ref) {}
  ~cf_ref_t() {
    if (m_ref != nullptr) {
      CFRelease(m_ref);
    }
  }
  cf_ref_t(const cf_ref_t&) = delete;
  cf_ref_t& operator=(const cf_ref_t&) = delete;
  T* out() { return &m_ref; }
  [[nodiscard]] T get() const { return m_ref; }

 private:
  T m_ref = nullptr;
};

cf_ref_t<CFURLRef> url_of(const std::filesystem::path& p) {
  const std::string s = p.string();
  return cf_ref_t<CFURLRef>(CFURLCreateFromFileSystemRepresentation(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(s.data()), static_cast<CFIndex>(s.size()),
      std::filesystem::is_directory(p)));
}

std::string status_text(OSStatus status) {
  cf_ref_t<CFStringRef> text(SecCopyErrorMessageString(status, nullptr));
  if (text.get() != nullptr) {
    char buf[512] = {};
    if (CFStringGetCString(text.get(), buf, sizeof(buf), kCFStringEncodingUTF8)) {
      return std::format("{} ({})", buf, status);
    }
  }
  return std::format("error {}", status);
}

}  // namespace

bool codesign_supported() {
  return true;
}

std::string verify_same_signer(const std::filesystem::path& candidate, const std::filesystem::path& reference) {
  const auto ref_url = url_of(reference);
  const auto new_url = url_of(candidate);
  if (ref_url.get() == nullptr || new_url.get() == nullptr) {
    return "cannot check the code signature (invalid path)";
  }
  cf_ref_t<SecStaticCodeRef> ref_code;
  OSStatus status = SecStaticCodeCreateWithPath(ref_url.get(), kSecCSDefaultFlags, ref_code.out());
  if (status != errSecSuccess) {
    return "cannot read the signature of the installed program: " + status_text(status);
  }
  cf_ref_t<SecRequirementRef> requirement;
  status = SecCodeCopyDesignatedRequirement(ref_code.get(), kSecCSDefaultFlags, requirement.out());
  if (status != errSecSuccess) {
    return "the installed program has no designated requirement: " + status_text(status);
  }
  cf_ref_t<SecStaticCodeRef> new_code;
  status = SecStaticCodeCreateWithPath(new_url.get(), kSecCSDefaultFlags, new_code.out());
  if (status != errSecSuccess) {
    return "cannot read the signature of the update: " + status_text(status);
  }
  status = SecStaticCodeCheckValidity(new_code.get(),
                                      kSecCSCheckAllArchitectures | kSecCSStrictValidate | kSecCSCheckNestedCode,
                                      requirement.get());
  if (status != errSecSuccess) {
    return "the update is not signed by the same publisher as the installed program: " + status_text(status);
  }
  return {};
}

#else

bool codesign_supported() {
  return false;
}

std::string verify_same_signer(const std::filesystem::path&, const std::filesystem::path&) {
  return {};
}

#endif

}  // namespace pshon::updater
