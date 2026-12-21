#pragma once

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace RLA {

enum class SaveMode { Replace, CreateNew };

// Keep the previous file until all bytes have been written and the handle is closed.
// The temporary file is on the same volume and belongs to this writer alone.
class FileOutput {
public:
    explicit FileOutput(const std::filesystem::path& path) : target_(path) {
        static std::atomic<uint64_t> sequence{0};
        for (;;) {
            temporary_ = path.parent_path() / std::format(L".rla-{}-{}.part", GetCurrentProcessId(), sequence++);
            if (temporary_ == target_) continue;
            handle_ = CreateFileW(temporary_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE) break;
            const auto error = GetLastError();
            if (error != ERROR_FILE_EXISTS) throw std::system_error(error, std::system_category(), "Create temporary file");
        }
    }

    FileOutput(const FileOutput&) = delete;
    FileOutput& operator=(const FileOutput&) = delete;

    ~FileOutput() {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        if (!temporary_.empty()) DeleteFileW(temporary_.c_str());
    }

    template<class... Args>
    void Print(std::format_string<Args...> format, Args&&... args) {
        std::format_to(std::back_inserter(buffer_), format, std::forward<Args>(args)...);
        if (buffer_.size() >= 65536) Flush();
    }

    void Commit(SaveMode mode = SaveMode::Replace) {
        Flush();
        if (!FlushFileBuffers(handle_)) throw std::system_error(GetLastError(), std::system_category(), "Flush file");
        if (!CloseHandle(handle_)) throw std::system_error(GetLastError(), std::system_category(), "Close file");
        handle_ = INVALID_HANDLE_VALUE;
        const DWORD flags = MOVEFILE_WRITE_THROUGH | (mode == SaveMode::Replace ? MOVEFILE_REPLACE_EXISTING : 0);
        if (!MoveFileExW(temporary_.c_str(), target_.c_str(), flags))
            throw std::system_error(GetLastError(), std::system_category(), "Publish file");
        temporary_.clear();
    }

private:
    void Flush() {
        size_t offset = 0;
        while (offset < buffer_.size()) {
            const DWORD chunk = static_cast<DWORD>((std::min)(buffer_.size() - offset, size_t{1} << 20));
            DWORD written = 0;
            if (!WriteFile(handle_, buffer_.data() + offset, chunk, &written, nullptr))
                throw std::system_error(GetLastError(), std::system_category(), "Write file");
            if (written == 0) throw std::runtime_error("Incomplete file write");
            offset += written;
        }
        buffer_.clear();
    }

    std::filesystem::path target_, temporary_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::string buffer_;
};

} // namespace RLA
