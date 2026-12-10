#include <carto/journal/journal.hpp>
#include <carto/core/filesystem.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cerrno>
#include <fstream>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

#ifdef _WIN32
#    define NOMINMAX
#    include <windows.h>
#else
#    include <fcntl.h>
#    include <sys/file.h>
#    include <unistd.h>
#endif

namespace carto::journal {

namespace {

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic io_error(std::string message) {
    return core::Diagnostic(core::ErrorCode::io_error, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

std::vector<std::string_view> split_fields(std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t start = 0U;
    while (start <= line.size()) {
        const std::size_t separator = line.find('\t', start);
        if (separator == std::string_view::npos) {
            fields.push_back(line.substr(start));
            break;
        }
        fields.push_back(line.substr(start, separator - start));
        start = separator + 1U;
    }
    return fields;
}

int hex_value(char value) {
    if (value >= '0' && value <= '9') {
        return value - '0';
    }
    if (value >= 'a' && value <= 'f') {
        return value - 'a' + 10;
    }
    if (value >= 'A' && value <= 'F') {
        return value - 'A' + 10;
    }
    return -1;
}

core::Result<std::vector<std::uint8_t>> decode_hex(std::string_view value) {
    if (value.size() % 2U != 0U) {
        return core::Result<std::vector<std::uint8_t>>::failure(invalid("hex field has an odd length"));
    }
    std::vector<std::uint8_t> result(value.size() / 2U);
    for (std::size_t index = 0U; index < result.size(); ++index) {
        const int high = hex_value(value[index * 2U]);
        const int low = hex_value(value[index * 2U + 1U]);
        if (high < 0 || low < 0) {
            return core::Result<std::vector<std::uint8_t>>::failure(
                invalid("hex field contains a non-hex character"));
        }
        result[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return core::Result<std::vector<std::uint8_t>>::success(std::move(result));
}

std::string encode_hex(std::span<const std::uint8_t> bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.resize(bytes.size() * 2U);
    for (std::size_t index = 0U; index < bytes.size(); ++index) {
        result[index * 2U] = digits[bytes[index] >> 4U];
        result[index * 2U + 1U] = digits[bytes[index] & 0x0fU];
    }
    return result;
}

core::Result<std::uint64_t> parse_uint64(std::string_view value) {
    if (value.empty()) {
        return core::Result<std::uint64_t>::failure(invalid("journal integer field is empty"));
    }
    std::uint64_t parsed = 0U;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) {
        return core::Result<std::uint64_t>::failure(invalid("journal integer field is invalid"));
    }
    return core::Result<std::uint64_t>::success(parsed);
}

Uuid make_uuid() {
    Uuid result;
    std::random_device random;
    for (auto& byte : result.bytes) {
        byte = static_cast<std::uint8_t>(random());
    }
    result.bytes[6] = static_cast<std::uint8_t>((result.bytes[6] & 0x0fU) | 0x40U);
    result.bytes[8] = static_cast<std::uint8_t>((result.bytes[8] & 0x3fU) | 0x80U);
    return result;
}

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

// Journal append is a read/validate/write transaction. Keep that transaction
// serialized for every Journal instance in this process and across cooperating
// Cartographer processes.
// The lock file is deliberately separate from the append-only journal so
// acquiring a lock cannot make a missing journal look like a malformed one.
std::mutex g_journal_mutex;

std::filesystem::path uncertainty_marker(std::filesystem::path path) {
    path += ".uncertain";
    return path;
}

class JournalFileLock final {
public:
    JournalFileLock() = default;
    JournalFileLock(const JournalFileLock&) = delete;
    JournalFileLock& operator=(const JournalFileLock&) = delete;

    ~JournalFileLock() { release(); }

    core::Result<void> acquire(const std::filesystem::path& journal_path, bool exclusive) {
        auto lock_path = journal_path;
        lock_path += ".lock";
        std::error_code path_error;
        lock_path = core::native_io_path(lock_path, path_error);
        if (path_error) return core::Result<void>::failure(io_error(
            "unable to resolve journal lock path"));
        const auto parent = lock_path.parent_path();
        if (!parent.empty()) {
            std::error_code error;
            core::create_directories(parent, error);
            if (error) return core::Result<void>::failure(io_error(
                "unable to create journal lock directory"));
        }
#ifdef _WIN32
        handle_ = CreateFileW(
            lock_path.wstring().c_str(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            return core::Result<void>::failure(io_error("unable to open journal lock"));
        }
        OVERLAPPED overlapped{};
        const DWORD flags = exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0U;
        if (!LockFileEx(handle_, flags, 0U, MAXDWORD, MAXDWORD, &overlapped)) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
            return core::Result<void>::failure(io_error("unable to acquire journal lock"));
        }
        locked_ = true;
#else
        fd_ = ::open(lock_path.c_str(), O_CREAT | O_RDWR, 0666);
        if (fd_ < 0) {
            return core::Result<void>::failure(io_error("unable to open journal lock"));
        }
        if (::flock(fd_, exclusive ? LOCK_EX : LOCK_SH) != 0) {
            ::close(fd_);
            fd_ = -1;
            return core::Result<void>::failure(io_error("unable to acquire journal lock"));
        }
        locked_ = true;
#endif
        return core::Result<void>::success();
    }

private:
    void release() noexcept {
#ifdef _WIN32
        if (handle_ == INVALID_HANDLE_VALUE) return;
        if (locked_) {
            OVERLAPPED overlapped{};
            static_cast<void>(UnlockFileEx(handle_, 0U, MAXDWORD, MAXDWORD, &overlapped));
        }
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
#else
        if (fd_ < 0) return;
        if (locked_) static_cast<void>(::flock(fd_, LOCK_UN));
        static_cast<void>(::close(fd_));
        fd_ = -1;
#endif
        locked_ = false;
    }

#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
    bool locked_ = false;
};

} // namespace

bool Uuid::is_zero() const noexcept {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t value) { return value == 0U; });
}

std::string Uuid::hex() const {
    return encode_hex(bytes);
}

core::Result<Uuid> Uuid::from_hex(std::string_view value) {
    if (value.size() != 32U) {
        return core::Result<Uuid>::failure(invalid("journal event id must contain 32 hex characters"));
    }
    const auto decoded = decode_hex(value);
    if (!decoded) {
        return core::Result<Uuid>::failure(decoded.error());
    }
    Uuid result;
    std::copy(decoded.value().begin(), decoded.value().end(), result.bytes.begin());
    return core::Result<Uuid>::success(result);
}

Journal::Journal(std::filesystem::path path, JournalLimits limits)
    : path_(std::move(path)), limits_(limits) {}

assets::Sha256Digest Journal::entry_digest(const JournalEntry& entry) {
    const std::string canonical = entry.event_id.hex() + "\t" +
        std::to_string(entry.revision_before.value()) + "\t" +
        std::to_string(entry.revision_after.value()) + "\t" +
        encode_hex(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(entry.event_type.data()), entry.event_type.size())) + "\t" +
        encode_hex(entry.payload) + "\t" +
        std::to_string(entry.committed_at_ms) + "\t" +
        entry.previous_entry_hash.hex();
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(canonical.data());
    return assets::sha256(std::span<const std::uint8_t>(bytes, canonical.size()));
}

std::string Journal::serialize_record(const JournalEntry& entry) const {
    return entry.event_id.hex() + "\t" + std::to_string(entry.revision_before.value()) + "\t" +
        std::to_string(entry.revision_after.value()) + "\t" +
        encode_hex(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(entry.event_type.data()), entry.event_type.size())) + "\t" +
        encode_hex(entry.payload) + "\t" + std::to_string(entry.committed_at_ms) + "\t" +
        entry.previous_entry_hash.hex() + "\t" + entry.entry_hash.hex();
}

core::Result<JournalEntry> Journal::parse_record(std::string_view line) const {
    if (line.size() > limits_.max_record_bytes) {
        return core::Result<JournalEntry>::failure(validation("journal record exceeds the configured limit"));
    }
    const auto fields = split_fields(line);
    if (fields.size() != 8U) {
        return core::Result<JournalEntry>::failure(validation("journal record has the wrong field count"));
    }
    const auto event_id = Uuid::from_hex(fields[0]);
    const auto before = parse_uint64(fields[1]);
    const auto after = parse_uint64(fields[2]);
    const auto timestamp = parse_uint64(fields[5]);
    const auto previous = assets::Sha256Digest::from_hex(fields[6]);
    const auto hash = assets::Sha256Digest::from_hex(fields[7]);
    if (fields[3].size() % 2U != 0U || fields[4].size() % 2U != 0U ||
        fields[3].size() / 2U > limits_.max_event_type_bytes ||
        fields[4].size() / 2U > limits_.max_payload_bytes) {
        return core::Result<JournalEntry>::failure(validation("journal record exceeds field limits"));
    }
    const auto event_type = decode_hex(fields[3]);
    const auto payload = decode_hex(fields[4]);
    if (!event_id || !before || !after || !event_type || !payload || !timestamp || !previous || !hash) {
        const auto& diagnostic = !event_id ? event_id.error() :
            !before ? before.error() : !after ? after.error() :
            !event_type ? event_type.error() : !payload ? payload.error() :
            !timestamp ? timestamp.error() : !previous ? previous.error() : hash.error();
        return core::Result<JournalEntry>::failure(diagnostic);
    }
    if (event_id.value().is_zero() || event_type.value().empty() ||
        event_type.value().size() > limits_.max_event_type_bytes ||
        payload.value().size() > limits_.max_payload_bytes) {
        return core::Result<JournalEntry>::failure(validation("journal record exceeds field limits"));
    }
    if (!std::all_of(event_type.value().begin(), event_type.value().end(),
                     [](std::uint8_t byte) { return byte >= 0x20U && byte != 0x7fU; })) {
        return core::Result<JournalEntry>::failure(validation("journal event type contains a control byte"));
    }
    JournalEntry entry;
    entry.event_id = event_id.value();
    entry.revision_before = core::Revision(before.value());
    entry.revision_after = core::Revision(after.value());
    entry.event_type.assign(reinterpret_cast<const char*>(event_type.value().data()), event_type.value().size());
    entry.payload = payload.value();
    entry.payload_digest = assets::sha256(entry.payload);
    entry.committed_at_ms = timestamp.value();
    entry.previous_entry_hash = previous.value();
    entry.entry_hash = hash.value();
    if (entry.revision_after <= entry.revision_before || entry_digest(entry) != entry.entry_hash) {
        return core::Result<JournalEntry>::failure(validation("journal record integrity check failed"));
    }
    return core::Result<JournalEntry>::success(std::move(entry));
}

core::Result<std::vector<JournalEntry>> Journal::read_all() const {
    std::lock_guard lock(g_journal_mutex);
    std::error_code error;
    const auto native_path = core::native_io_path(path_, error);
    if (error) return core::Result<std::vector<JournalEntry>>::failure(
        io_error("unable to resolve journal path"));
    const bool journal_exists = std::filesystem::exists(native_path, error);
    if (error) {
        return core::Result<std::vector<JournalEntry>>::failure(
            io_error("unable to inspect journal path"));
    }
    auto lock_path = native_path;
    lock_path += ".lock";
    const bool lock_exists = std::filesystem::exists(lock_path, error);
    if (error) {
        return core::Result<std::vector<JournalEntry>>::failure(
            io_error("unable to inspect journal lock path"));
    }
    if (!journal_exists && !lock_exists) {
        return read_all_unlocked();
    }
    JournalFileLock file_lock;
    if (auto result = file_lock.acquire(path_, false); !result) {
        return core::Result<std::vector<JournalEntry>>::failure(result.error());
    }
    return read_all_unlocked();
}

core::Result<std::vector<JournalEntry>> Journal::read_all_unlocked() const {
    std::error_code error;
    const auto native_path = core::native_io_path(path_, error);
    if (error) return core::Result<std::vector<JournalEntry>>::failure(
        io_error("unable to resolve journal path"));
    if (std::filesystem::exists(uncertainty_marker(native_path), error)) {
        return core::Result<std::vector<JournalEntry>>::failure(
            io_error("journal has an unresolved append uncertainty marker"));
    }
    if (error) {
        return core::Result<std::vector<JournalEntry>>::failure(
            io_error("unable to inspect journal uncertainty marker"));
    }
    if (!std::filesystem::exists(native_path, error)) {
        if (error) {
            return core::Result<std::vector<JournalEntry>>::failure(io_error("unable to inspect journal path"));
        }
        return core::Result<std::vector<JournalEntry>>::success({});
    }
    const auto file_size = std::filesystem::file_size(native_path, error);
    if (error) {
        return core::Result<std::vector<JournalEntry>>::failure(
            io_error("unable to inspect journal size"));
    }
    if (file_size > limits_.max_file_bytes) {
        return core::Result<std::vector<JournalEntry>>::failure(
            validation("journal file exceeds the configured limit"));
    }
    std::ifstream stream(native_path, std::ios::binary);
    if (!stream) {
        return core::Result<std::vector<JournalEntry>>::failure(io_error("unable to open journal"));
    }
    std::string header;
    if (!std::getline(stream, header) || header != kHeader) {
        return core::Result<std::vector<JournalEntry>>::failure(validation("journal header is invalid"));
    }
    std::vector<JournalEntry> entries;
    std::set<Uuid> event_ids;
    assets::Sha256Digest previous_hash;
    core::Revision previous_revision;
    std::string line;
    while (std::getline(stream, line)) {
        if (line.empty()) {
            return core::Result<std::vector<JournalEntry>>::failure(validation("journal contains an empty record"));
        }
        const auto parsed = parse_record(line);
        if (!parsed) {
            return core::Result<std::vector<JournalEntry>>::failure(parsed.error());
        }
        const JournalEntry& entry = parsed.value();
        if (!event_ids.insert(entry.event_id).second) {
            return core::Result<std::vector<JournalEntry>>::failure(validation("journal contains a duplicate event id"));
        }
        if (entry.previous_entry_hash != previous_hash || entry.revision_before != previous_revision) {
            return core::Result<std::vector<JournalEntry>>::failure(validation("journal hash or revision chain is broken"));
        }
        previous_hash = entry.entry_hash;
        previous_revision = entry.revision_after;
        entries.push_back(entry);
        if (entries.size() > limits_.max_entries) {
            return core::Result<std::vector<JournalEntry>>::failure(
                validation("journal contains too many entries"));
        }
    }
    if (!stream.eof()) {
        return core::Result<std::vector<JournalEntry>>::failure(io_error("unable to read journal"));
    }
    return core::Result<std::vector<JournalEntry>>::success(std::move(entries));
}

core::Result<JournalEntry> Journal::append(const JournalAppend& request) {
    if (request.event_type.empty() || request.event_type.size() > limits_.max_event_type_bytes ||
        request.event_type.find_first_of("\t\r\n") != std::string::npos ||
        !std::all_of(request.event_type.begin(), request.event_type.end(),
                     [](unsigned char byte) { return byte >= 0x20U && byte != 0x7fU; })) {
        return core::Result<JournalEntry>::failure(invalid("journal event type is invalid or too long"));
    }
    if (request.payload.size() > limits_.max_payload_bytes) {
        return core::Result<JournalEntry>::failure(invalid("journal payload exceeds the configured limit"));
    }
    std::lock_guard lock(g_journal_mutex);
    JournalFileLock file_lock;
    if (auto result = file_lock.acquire(path_, true); !result) {
        return core::Result<JournalEntry>::failure(result.error());
    }
    const auto existing = read_all_unlocked();
    if (!existing) {
        return core::Result<JournalEntry>::failure(existing.error());
    }
    const core::Revision current = existing.value().empty()
        ? core::Revision{}
        : existing.value().back().revision_after;
    if (request.revision_before != current) {
        return core::Result<JournalEntry>::failure(stale("journal append revision does not match the current tail"));
    }
    if (request.revision_after <= request.revision_before) {
        return core::Result<JournalEntry>::failure(invalid("journal revision must advance"));
    }
    if (request.revision_after.exhausted() && request.revision_before.exhausted()) {
        return core::Result<JournalEntry>::failure(invalid("journal revision is exhausted"));
    }
    if (existing.value().size() >= limits_.max_entries) {
        return core::Result<JournalEntry>::failure(invalid("journal entry count would exceed the configured limit"));
    }

    JournalEntry entry;
    entry.event_id = make_uuid();
    entry.revision_before = request.revision_before;
    entry.revision_after = request.revision_after;
    entry.event_type = request.event_type;
    entry.payload.assign(request.payload.begin(), request.payload.end());
    entry.payload_digest = assets::sha256(entry.payload);
    entry.committed_at_ms = request.committed_at_ms.value_or(now_ms());
    if (!existing.value().empty()) {
        entry.previous_entry_hash = existing.value().back().entry_hash;
    }
    entry.entry_hash = entry_digest(entry);
    const std::string record = serialize_record(entry);
    if (record.size() > limits_.max_record_bytes) {
        return core::Result<JournalEntry>::failure(invalid("journal record exceeds the configured limit"));
    }

    std::error_code error;
    const auto native_path = core::native_io_path(path_, error);
    if (error) return core::Result<JournalEntry>::failure(io_error(
        "unable to resolve journal path"));
    const auto parent = native_path.parent_path();
    if (!parent.empty()) {
        core::create_directories(parent, error);
        if (error) {
            return core::Result<JournalEntry>::failure(io_error("unable to create journal directory"));
        }
    }
    const bool exists = std::filesystem::exists(native_path, error);
    if (error) {
        return core::Result<JournalEntry>::failure(io_error("unable to inspect journal before append"));
    }
    bool needs_header = !exists;
    if (exists) {
        const auto size = std::filesystem::file_size(native_path, error);
        if (error) {
            return core::Result<JournalEntry>::failure(io_error("unable to inspect journal size"));
        }
        needs_header = size == 0U;
    }
    const auto original_size = exists ? std::filesystem::file_size(native_path, error) : 0U;
    if (error) {
        return core::Result<JournalEntry>::failure(io_error("unable to record journal append boundary"));
    }
    // Check the resulting file before creating the uncertainty marker or
    // writing any bytes. Otherwise a successful append could create a journal
    // that this same instance refuses to read on the next operation.
    if (original_size > limits_.max_file_bytes) {
        return core::Result<JournalEntry>::failure(invalid("journal file exceeds the configured limit"));
    }
    std::uintmax_t remaining = limits_.max_file_bytes - original_size;
    const auto consume = [&remaining](std::uintmax_t bytes) {
        if (bytes > remaining) return false;
        remaining -= bytes;
        return true;
    };
    if ((needs_header && !consume(kHeader.size() + 1U)) || !consume(record.size()) || !consume(1U)) {
        return core::Result<JournalEntry>::failure(invalid("journal append would exceed the configured file limit"));
    }
    // Persist the uncertainty boundary before touching journal bytes. A failed
    // rollback, close, or cleanup must remain visible to a new process.
    const auto marker_path = uncertainty_marker(native_path);
    std::ofstream pending(marker_path, std::ios::binary | std::ios::trunc);
    if (!pending) {
        return core::Result<JournalEntry>::failure(io_error("unable to create journal uncertainty marker"));
    }
    pending << "CARTOGRAPHER_JOURNAL_UNCERTAIN_V1\n";
    pending.flush();
    pending.close();
    if (!pending) {
        return core::Result<JournalEntry>::failure(io_error("unable to persist journal uncertainty marker"));
    }
    const auto clear_marker = [&]() -> core::Result<void> {
        std::error_code cleanup_error;
        std::filesystem::remove(marker_path, cleanup_error);
        if (cleanup_error) {
            return core::Result<void>::failure(io_error("unable to clear journal uncertainty marker"));
        }
        return core::Result<void>::success();
    };
    std::ofstream stream(native_path, std::ios::binary | std::ios::app);
    if (!stream) {
        if (auto cleared = clear_marker(); !cleared) {
            return core::Result<JournalEntry>::failure(cleared.error());
        }
        return core::Result<JournalEntry>::failure(io_error("unable to open journal for append"));
    }
    if (needs_header) {
        stream << kHeader << '\n';
    }
    stream << record << '\n';
    stream.flush();
    stream.close();
    if (!stream) {
        std::error_code rollback_error;
        if (exists) {
            std::filesystem::resize_file(native_path, original_size, rollback_error);
        } else {
            std::filesystem::remove(native_path, rollback_error);
        }
        if (rollback_error) {
            return core::Result<JournalEntry>::failure(
                io_error("journal append failed and partial-record rollback failed; uncertainty marker retained"));
        }
        if (auto cleared = clear_marker(); !cleared) {
            return core::Result<JournalEntry>::failure(cleared.error());
        }
        return core::Result<JournalEntry>::failure(io_error("unable to append journal record"));
    }
    if (auto cleared = clear_marker(); !cleared) {
        return core::Result<JournalEntry>::failure(cleared.error());
    }
    return core::Result<JournalEntry>::success(std::move(entry));
}

core::Result<void> Journal::verify() const {
    const auto entries = read_all();
    if (!entries) {
        return core::Result<void>::failure(entries.error());
    }
    return core::Result<void>::success();
}

core::Result<core::Revision> Journal::current_revision() const {
    const auto entries = read_all();
    if (!entries) {
        return core::Result<core::Revision>::failure(entries.error());
    }
    return core::Result<core::Revision>::success(
        entries.value().empty() ? core::Revision{} : entries.value().back().revision_after);
}

core::Result<void> Journal::replay_from(
    core::Revision checkpoint_revision,
    const std::function<core::Result<void>(const JournalEntry&)>& apply) const {
    if (!apply) {
        return core::Result<void>::failure(invalid("journal replay requires an apply callback"));
    }
    const auto entries = read_all();
    if (!entries) {
        return core::Result<void>::failure(entries.error());
    }
    const core::Revision current = entries.value().empty()
        ? core::Revision{}
        : entries.value().back().revision_after;
    if (checkpoint_revision > current) {
        return core::Result<void>::failure(stale("checkpoint revision is newer than the journal"));
    }
    for (const auto& entry : entries.value()) {
        if (entry.revision_after <= checkpoint_revision) {
            continue;
        }
        if (auto result = apply(entry); !result) {
            return result;
        }
    }
    return core::Result<void>::success();
}

} // namespace carto::journal
