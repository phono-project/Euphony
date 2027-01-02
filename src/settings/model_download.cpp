#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "model_download.h"

#include "common/win_util.h"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using nlohmann::json;

void check_cancelled(const std::stop_token& stop) {
    if (stop.stop_requested()) throw std::runtime_error("已取消模型下载");
}

class WinHandle {
public:
    explicit WinHandle(HINTERNET value = nullptr) : value_(value) {}
    ~WinHandle() { if (value_) WinHttpCloseHandle(value_); }
    WinHandle(const WinHandle&) = delete;
    WinHandle& operator=(const WinHandle&) = delete;
    HINTERNET get() const { return value_; }
    explicit operator bool() const { return value_ != nullptr; }
private:
    HINTERNET value_;
};

class HashHandle {
public:
    HashHandle() {
        if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
            throw std::runtime_error("Cannot initialize SHA-256");
        DWORD size = 0;
        if (!BCRYPT_SUCCESS(BCryptGetProperty(algorithm_, BCRYPT_OBJECT_LENGTH,
                reinterpret_cast<PUCHAR>(&object_size_), sizeof(object_size_), &size, 0)))
            throw std::runtime_error("Cannot query SHA-256 state size");
        object_.resize(object_size_);
        if (!BCRYPT_SUCCESS(BCryptCreateHash(algorithm_, &hash_, object_.data(), object_size_, nullptr, 0, 0)))
            throw std::runtime_error("Cannot create SHA-256 state");
    }
    ~HashHandle() {
        if (hash_) BCryptDestroyHash(hash_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    void add(const void* data, size_t size) {
        if (size && !BCRYPT_SUCCESS(BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)),
                static_cast<ULONG>(size), 0))) throw std::runtime_error("Cannot calculate SHA-256");
    }
    std::string finish() {
        std::array<unsigned char, 32> digest{};
        if (!BCRYPT_SUCCESS(BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0)))
            throw std::runtime_error("Cannot finish SHA-256");
        std::ostringstream result;
        result << std::hex;
        for (const auto byte : digest) result << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
        return result.str();
    }
private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    ULONG object_size_ = 0;
    std::vector<unsigned char> object_;
};

std::wstring quote(const std::filesystem::path& value) {
    const auto text = value.wstring();
    std::wstring result = L"\"";
    for (const auto character : text) {
        if (character == L'\"') result += L"\\\"";
        else result += character;
    }
    result += L"\"";
    return result;
}

std::wstring system_tar() {
    wchar_t directory[MAX_PATH]{};
    const auto size = GetSystemDirectoryW(directory, static_cast<UINT>(std::size(directory)));
    if (!size || size >= std::size(directory)) throw std::runtime_error("Cannot locate the Windows system directory");
    const auto tar = std::filesystem::path(directory) / L"tar.exe";
    if (!std::filesystem::is_regular_file(tar)) throw std::runtime_error("Windows tar.exe is unavailable");
    return tar.wstring();
}

struct ExtractorStillRunning : std::runtime_error { using std::runtime_error::runtime_error; };

void wait_for_extractor(HANDLE process, const std::stop_token& stop, DWORD timeout_ms) {
    const auto deadline = GetTickCount64() + timeout_ms;
    DWORD wait;
    do {
        wait = WaitForSingleObject(process, 100);
    } while (wait == WAIT_TIMEOUT && !stop.stop_requested() && GetTickCount64() < deadline);
    if (wait != WAIT_OBJECT_0) {
        // Termination is asynchronous. Never remove staging while tar may still be writing.
        TerminateProcess(process, ERROR_CANCELLED);
        if (WaitForSingleObject(process, 5000) != WAIT_OBJECT_0)
            throw ExtractorStillRunning("无法确认解压进程已退出，已保留临时目录。");
        check_cancelled(stop);
        throw std::runtime_error(wait == WAIT_TIMEOUT ? "Windows tar.exe 解压超时" : "无法等待解压进程退出");
    }
    check_cancelled(stop);
    DWORD exit_code = 0;
    if (!GetExitCodeProcess(process, &exit_code) || exit_code != 0)
        throw std::runtime_error("Windows tar.exe 无法解压模型包");
}

void extract_archive(const std::filesystem::path& archive, const std::filesystem::path& destination,
    const std::stop_token& stop, DWORD timeout_ms = 10 * 60 * 1000) {
    check_cancelled(stop);
    std::filesystem::create_directories(destination);
    std::wstring command = quote(system_tar()) + L" -xf " + quote(archive) + L" -C " + quote(destination);
    std::vector<wchar_t> mutable_command(command.begin(), command.end());
    mutable_command.push_back(L'\0');
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, mutable_command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, nullptr, &startup, &process))
        throw std::runtime_error("Cannot start Windows tar.exe");
    CloseHandle(process.hThread);
    euphony::UniqueHandle extractor(process.hProcess);
    wait_for_extractor(extractor.get(), stop, timeout_ms);
}

void check_zip_zstandard(const std::filesystem::path& staging, const std::stop_token& stop) {
    // Listing a ZIP or reading its uncompressed manifest does not exercise method 93.
    // Python 3.14: with ZipFile("probe.zip", "w") as z:
    //     z.writestr(ZipInfo("probe.txt"), b"OK", compress_type=ZIP_ZSTANDARD)
    static constexpr unsigned char probe[] = {
        0x50, 0x4b, 0x03, 0x04, 0x3f, 0x00, 0x00, 0x00, 0x5d, 0x00, 0x00, 0x00, 0x21, 0x00, 0x2d, 0xd9,
        0x36, 0xd7, 0x0b, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x70, 0x72,
        0x6f, 0x62, 0x65, 0x2e, 0x74, 0x78, 0x74, 0x28, 0xb5, 0x2f, 0xfd, 0x00, 0x58, 0x11, 0x00, 0x00,
        0x4f, 0x4b, 0x50, 0x4b, 0x01, 0x02, 0x3f, 0x00, 0x3f, 0x00, 0x00, 0x00, 0x5d, 0x00, 0x00, 0x00,
        0x21, 0x00, 0x2d, 0xd9, 0x36, 0xd7, 0x0b, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x09, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x01, 0x00, 0x00, 0x00, 0x00,
        0x70, 0x72, 0x6f, 0x62, 0x65, 0x2e, 0x74, 0x78, 0x74, 0x50, 0x4b, 0x05, 0x06, 0x00, 0x00, 0x00,
        0x00, 0x01, 0x00, 0x01, 0x00, 0x37, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    check_cancelled(stop);
    const auto archive = staging / L"probe.zip";
    const auto marker = staging / L"probe.txt";
    std::ofstream output(archive, std::ios::binary);
    output.write(reinterpret_cast<const char*>(probe), sizeof(probe));
    output.close();
    if (!output) throw std::runtime_error("无法写入解压测试文件，请检查目录权限和磁盘空间。");
    try {
        extract_archive(archive, staging, stop, 15000);
        std::ifstream input(marker, std::ios::binary);
        if (input.get() != 'O' || input.get() != 'K' || input.get() != std::char_traits<char>::eof())
            throw std::runtime_error("解压测试结果不正确");
    } catch (const ExtractorStillRunning&) {
        throw;
    } catch (const std::runtime_error& error) {
        check_cancelled(stop);
        throw std::runtime_error(std::string("Windows tar.exe 未通过 ZIP/Zstandard 解压测试，尚未下载模型。") +
            "请按 README 的「模型配置」说明手动下载并解压两个包。\n" + error.what());
    }
    std::filesystem::remove(marker);
    std::filesystem::remove(archive);
}

std::string replace_all(std::string value, const std::string& needle, const std::string& replacement) {
    size_t position = 0;
    while ((position = value.find(needle, position)) != std::string::npos) {
        value.replace(position, needle.size(), replacement);
        position += replacement.size();
    }
    return value;
}

std::string source_url(const json& source, const json& lock, const json& package) {
    auto base = source.at("base_url").get<std::string>();
    base = replace_all(std::move(base), "{repository}", lock.at("repository").get<std::string>());
    const auto revision = source.value("revision", lock.at("revision").get<std::string>());
    base = replace_all(std::move(base), "{revision}", revision);
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + "/" + package.at("path").get<std::string>();
}

std::string sha256_file(const std::filesystem::path& file, const std::stop_token& stop) {
    std::ifstream input(file, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open extracted model file");
    HashHandle hash;
    std::vector<char> buffer(1 << 20);
    while (input) {
        check_cancelled(stop);
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0) hash.add(buffer.data(), static_cast<size_t>(count));
    }
    if (!input.eof()) throw std::runtime_error("Cannot read extracted model file");
    return hash.finish();
}

void validate_package(const std::filesystem::path& root, const json& manifest, const std::string& kind,
    const std::stop_token& stop) {
    if (manifest.value("kind", "") != kind) throw std::runtime_error("The downloaded package has an unexpected manifest kind");
    const auto files = manifest.find("files");
    if (files == manifest.end() || !files->is_array() || files->empty()) throw std::runtime_error("The package has no file entries");
    for (const auto& entry : *files) {
        const auto relative = std::filesystem::path(euphony::wide(entry.at("path").get<std::string>()));
        if (!relative.has_filename() || relative.has_root_path() || relative.native().find(L'\0') != std::wstring::npos ||
            relative.native().find(L':') != std::wstring::npos ||
            std::any_of(relative.begin(), relative.end(), [](const auto& part) { return part == L"." || part == L".."; }))
            throw std::runtime_error("The package contains an unsafe path");
        const auto file = root / relative;
        if (!std::filesystem::is_regular_file(file)) throw std::runtime_error("The downloaded package is missing " + entry.at("path").get<std::string>());
        if (std::filesystem::file_size(file) != entry.at("size").get<uint64_t>()) throw std::runtime_error("The downloaded package has a size mismatch");
        if (sha256_file(file, stop) != entry.at("sha256").get<std::string>()) throw std::runtime_error("The downloaded package has a SHA-256 mismatch");
    }
}

void read_manifest(const std::filesystem::path& directory, const std::string& kind, const std::stop_token& stop) {
    check_cancelled(stop);
    const auto path = directory / L"manifest.json";
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("The downloaded package has no manifest.json");
    json manifest;
    input >> manifest;
    validate_package(directory, manifest, kind, stop);
}

struct ArchiveWriteError : std::runtime_error { using std::runtime_error::runtime_error; };

void download_file(const std::string& url, const std::filesystem::path& output, uint64_t expected_size,
    const std::string& expected_sha256, const std::string& package, const std::string& source,
    const euphony::ModelDownloadProgress& progress, const std::stop_token& stop) {
    const auto wide_url = euphony::wide(url);
    URL_COMPONENTSW components{};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wide_url.c_str(), 0, 0, &components)) throw std::runtime_error("Invalid model download URL");
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring path(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength) path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    WinHandle session(WinHttpOpen(L"Euphony model setup/" EUPHONY_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) throw std::runtime_error("Cannot initialize Windows HTTP");
    // Synchronous WinHTTP calls must finish before their handles can be closed.
    if (!WinHttpSetTimeouts(session.get(), 15000, 15000, 15000, 30000))
        throw std::runtime_error("Cannot set model download timeouts");
    WinHandle connection(WinHttpConnect(session.get(), host.c_str(), components.nPort, 0));
    if (!connection) throw std::runtime_error("Cannot connect to the model source");
    const DWORD flags = components.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    WinHandle request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!request) throw std::runtime_error("Cannot create the model download request");
    check_cancelled(stop);
    if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
        throw std::runtime_error("Cannot send model download request");
    check_cancelled(stop);
    if (!WinHttpReceiveResponse(request.get(), nullptr))
        throw std::runtime_error("The model source did not respond");
    DWORD status = 0, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX) || status < 200 || status >= 300)
        throw std::runtime_error("The model source returned HTTP " + std::to_string(status));

    std::ofstream output_stream(output, std::ios::binary | std::ios::trunc);
    if (!output_stream) throw ArchiveWriteError("无法创建临时模型包，请检查目录权限和磁盘空间。");
    HashHandle hash;
    std::vector<char> buffer(1 << 20);
    uint64_t received = 0;
    uint64_t last_report = 0;
    while (true) {
        check_cancelled(stop);
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &available)) throw std::runtime_error("The model download was interrupted");
        if (!available) break;
        while (available) {
            check_cancelled(stop);
            DWORD read = 0;
            const DWORD amount = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
            if (!WinHttpReadData(request.get(), buffer.data(), amount, &read) || !read)
                throw std::runtime_error("The model download was interrupted");
            received += read;
            if (received > expected_size) throw std::runtime_error("The model source returned an oversized archive");
            output_stream.write(buffer.data(), read);
            if (!output_stream) throw ArchiveWriteError("无法写入临时模型包，请检查磁盘空间。");
            hash.add(buffer.data(), read);
            available -= read;
            if (progress && (received - last_report >= (1u << 20) || received == expected_size)) {
                progress({{"phase", "download"}, {"package", package}, {"source", source},
                    {"received", received}, {"total", expected_size}});
                last_report = received;
            }
        }
    }
    output_stream.close();
    if (!output_stream) throw ArchiveWriteError("无法完成写入临时模型包，请检查磁盘空间。");
    if (received != expected_size || hash.finish() != expected_sha256)
        throw std::runtime_error("The model archive failed its size or SHA-256 check");
}

struct DownloadedPackage { std::filesystem::path archive; std::string source; };

DownloadedPackage download_with_fallback(json& lock, const json& package, const std::string& package_id,
    const std::filesystem::path& downloads, const euphony::ModelDownloadProgress& progress, const std::stop_token& stop) {
    std::vector<std::string> failures;
    auto& sources = lock.at("download_sources");
    for (auto it = sources.begin(); it != sources.end(); ++it) {
        check_cancelled(stop);
        const auto& source = *it;
        const auto source_id = source.at("id").get<std::string>();
        const auto label = source.value("label", source_id);
        const auto partial = downloads / (package_id + ".zip.partial");
        std::error_code ignored;
        std::filesystem::remove(partial, ignored);
        if (progress) progress({{"phase", "connecting"}, {"package", package_id}, {"source", label}});
        check_cancelled(stop);
        try {
            download_file(source_url(source, lock, package), partial, package.at("size").get<uint64_t>(),
                package.at("sha256").get<std::string>(), package_id, label, progress, stop);
        } catch (const ArchiveWriteError&) {
            throw;
        } catch (const std::exception& error) {
            check_cancelled(stop);
            failures.push_back(label + ": " + error.what());
            std::filesystem::remove(partial, ignored);
            continue;
        }
        const auto archive = downloads / (package_id + ".zip");
        std::filesystem::rename(partial, archive);
        // This catalog is local to one download. Keep the other mirrors in order.
        std::rotate(sources.begin(), it, it + 1);
        return {archive, label};
    }
    std::ostringstream message;
    message << "无法下载" << package_id << "包";
    for (const auto& failure : failures) message << "\n" << failure;
    throw std::runtime_error(message.str());
}

std::string unique_suffix() {
    return std::to_string(GetTickCount64()) + "-" + std::to_string(GetCurrentProcessId());
}

} // namespace

namespace euphony {

nlohmann::json download_models(const std::filesystem::path& executable_directory,
    const ModelDownloadProgress& progress, std::stop_token stop) {
    check_cancelled(stop);
    const auto catalog = executable_directory / L"data/dependencies.json";
    std::ifstream input(catalog, std::ios::binary);
    if (!input) throw std::runtime_error("安装包缺少模型下载清单");
    auto lock = json::parse(input).at("model");
    if (!lock.contains("download_sources") || !lock.at("download_sources").is_array() || lock.at("download_sources").empty())
        throw std::runtime_error("模型下载清单没有可用来源");
    const auto root = user_directory() / L"models";
    const auto revision = wide(lock.at("revision").get<std::string>());
    const auto final_root = root / revision;
    const auto model_directory = final_root / L"model";
    const auto dictionary_directory = final_root / L"base";
    std::error_code ignored;
    std::filesystem::create_directories(root);
    if (std::filesystem::exists(final_root)) {
        try {
            read_manifest(model_directory, "model", stop);
            read_manifest(dictionary_directory, "dictionary", stop);
        } catch (const std::exception& error) {
            check_cancelled(stop);
            throw std::runtime_error("本地模型或召回词典未通过校验，请将以下目录移走后重试：\n" +
                utf8(final_root.wstring()) + "\n" + error.what());
        }
        return {{"ok", true}, {"reused", true}, {"revision", lock.at("revision")},
            {"model_directory", utf8(model_directory.wstring())},
            {"dictionary_directory", utf8(dictionary_directory.wstring())}};
    }
    const auto staging = root / (revision + L".staging-" + wide(unique_suffix()));
    if (!std::filesystem::create_directory(staging))
        throw std::runtime_error("模型下载临时目录已存在，请重试");
    try {
        if (progress) progress({{"phase", "checking_extractor"}});
        check_zip_zstandard(staging, stop);
        if (progress) progress({{"phase", "starting"}});
        const auto model = download_with_fallback(lock, lock.at("packages").at("model"), "model", staging, progress, stop);
        const auto base = download_with_fallback(lock, lock.at("packages").at("base"), "base", staging, progress, stop);
        if (progress) progress({{"phase", "extracting"}});
        extract_archive(model.archive, staging / L"model", stop);
        extract_archive(base.archive, staging / L"base", stop);
        read_manifest(staging / L"model", "model", stop);
        read_manifest(staging / L"base", "dictionary", stop);
        std::filesystem::remove(model.archive, ignored);
        std::filesystem::remove(base.archive, ignored);
        check_cancelled(stop);
        std::filesystem::rename(staging, final_root);
        if (progress) progress({{"phase", "completed"}});
        return {{"ok", true}, {"reused", false}, {"revision", lock.at("revision")},
            {"model_directory", utf8(model_directory.wstring())},
            {"dictionary_directory", utf8(dictionary_directory.wstring())},
            {"model_source", model.source}, {"dictionary_source", base.source}};
    } catch (const ExtractorStillRunning&) {
        throw;
    } catch (...) {
        std::filesystem::remove_all(staging, ignored);
        throw;
    }
}

} // namespace euphony
