/**
 * @file file_source.cpp
 * @brief Lectura por posición de archivos.
 */
#include "vtvcore/file_source.h"
#include "vtvcore/util.h"

#include <mutex>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace vtv {

namespace {

#ifdef _WIN32
class WinFile : public FileSource {
public:
    explicit WinFile(HANDLE h) : h_(h)
    {
        LARGE_INTEGER s{};
        if (GetFileSizeEx(h_, &s)) size_ = static_cast<uint64_t>(s.QuadPart);
    }
    ~WinFile() override { CloseHandle(h_); }
    uint64_t size() const override { return size_; }
    long long readAt(uint64_t offset, void* buf, size_t len) override
    {
        if (offset >= size_) return 0;
        if (len > 0x7FFFFFFF) len = 0x7FFFFFFF;
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFu);
        ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
        DWORD got = 0;
        if (!ReadFile(h_, buf, static_cast<DWORD>(len), &got, &ov)) {
            return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
        }
        return static_cast<long long>(got);
    }

private:
    HANDLE h_;
    uint64_t size_ = 0;
};
#else
class FdFile : public FileSource {
public:
    explicit FdFile(int fd) : fd_(fd)
    {
        struct stat st {};
        if (fstat(fd_, &st) == 0) size_ = static_cast<uint64_t>(st.st_size);
    }
    ~FdFile() override { ::close(fd_); }
    uint64_t size() const override { return size_; }
    long long readAt(uint64_t offset, void* buf, size_t len) override
    {
        if (offset >= size_) return 0;
        const ssize_t n = ::pread(fd_, buf, len, static_cast<off_t>(offset));
        return n < 0 ? -1 : static_cast<long long>(n);
    }

private:
    int fd_;
    uint64_t size_ = 0;
};
#endif

} // namespace

std::shared_ptr<FileSource> openFileSource(const std::filesystem::path& path)
{
#ifdef _WIN32
    // FILE_SHARE_*: el usuario puede seguir abriendo o moviendo el archivo mientras se envía.
    HANDLE h = CreateFileW(path.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    return std::make_shared<WinFile>(h);
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return nullptr;
    return std::make_shared<FdFile>(fd);
#endif
}

#ifndef _WIN32
std::shared_ptr<FileSource> fileSourceFromFd(int fd)
{
    if (fd < 0) return nullptr;
    return std::make_shared<FdFile>(fd);
}
#endif

std::string mimeFromExtension(const std::string& fileName)
{
    const size_t dot = fileName.rfind('.');
    if (dot == std::string::npos) return {};
    const std::string ext = util::toLower(fileName.substr(dot + 1));
    static const struct { const char* ext; const char* mime; } table[] = {
        {"mp4", "video/mp4"}, {"m4v", "video/mp4"}, {"mkv", "video/x-matroska"}, {"webm", "video/webm"},
        {"avi", "video/x-msvideo"}, {"mov", "video/quicktime"}, {"wmv", "video/x-ms-wmv"}, {"flv", "video/x-flv"},
        {"ts", "video/mp2t"}, {"m2ts", "video/mp2t"}, {"mts", "video/mp2t"}, {"mpg", "video/mpeg"},
        {"mpeg", "video/mpeg"}, {"3gp", "video/3gpp"}, {"ogv", "video/ogg"}, {"m3u8", "application/vnd.apple.mpegurl"},
        {"mpd", "application/dash+xml"},
        {"mp3", "audio/mpeg"}, {"m4a", "audio/mp4"}, {"aac", "audio/aac"}, {"flac", "audio/flac"},
        {"wav", "audio/wav"}, {"ogg", "audio/ogg"}, {"oga", "audio/ogg"}, {"opus", "audio/opus"},
        {"wma", "audio/x-ms-wma"},
        {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"png", "image/png"}, {"gif", "image/gif"},
        {"bmp", "image/bmp"}, {"webp", "image/webp"},
        {"srt", "application/x-subrip"}, {"vtt", "text/vtt"}, {"ass", "text/x-ssa"}, {"ssa", "text/x-ssa"},
    };
    for (const auto& t : table)
        if (ext == t.ext) return t.mime;
    return {};
}

} // namespace vtv
