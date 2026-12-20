#include "doctest/doctest/doctest.h"

#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/src/Crypto.hpp"
#include "Logger/api/Logger.hpp"
#include "test_helpers.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

using FS::PackArchive;
using FS::PackWriter;

namespace
{
    // "Музыка/Тема.ogg" in UTF-8, spelt as bytes so the source charset does not matter.
    const std::string UTF8_NAME = "\xD0\x9C\xD1\x83\xD0\xB7\xD1\x8B\xD0\xBA\xD0\xB0/\xD0\xA2\xD0\xB5\xD0\xBC\xD0\xB0.ogg";

    // size bytes that differ from one position to the next, so a misplaced read shows.
    std::string Pattern(size_t size, unsigned seed)
    {
        std::string bytes(size, '\0');
        for (size_t i = 0; i < size; ++i)
        {
            bytes[i] = static_cast<char>((i * 131 + seed * 7 + (i >> 16)) & 0xFF);
        }
        return bytes;
    }

    std::string ToString(const std::vector<std::byte>& bytes)
    {
        return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    std::string ReadWhole(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    void Overwrite(const std::filesystem::path& path, const std::string& bytes)
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }

    template<typename T>
    void Poke(std::string& bytes, size_t offset, T value)
    {
        for (size_t i = 0; i < sizeof(T); ++i)
        {
            bytes[offset + i] = static_cast<char>((static_cast<uint64_t>(value) >> (8 * i)) & 0xFF);
        }
    }

    // A key for the encrypted cases: bytes 1 to 32.
    FS::PackKey MakeKey(unsigned first = 1)
    {
        FS::PackKey key{};
        for (size_t i = 0; i < key.size(); ++i)
        {
            key[i] = static_cast<std::byte>(first + i);
        }
        return key;
    }

    // Keys made once for the signed cases: a real ECDSA key pair, and its own encryption key.
    const FS::PackSecrets& TestSecrets()
    {
        static const FS::PackSecrets secrets = []
        {
            std::optional<FS::PackSecrets> made = FS::GeneratePackSecrets();
            REQUIRE(made);
            return *made;
        }();
        return secrets;
    }

    // The three ways an archive is written, for tests that must pass all of them.
    enum class PackMode
    {
        Plain,
        Encrypted, // with MakeKey()
        Signed,    // with TestSecrets()
    };
    struct Plain
    {
        static constexpr PackMode MODE = PackMode::Plain;
    };
    struct Encrypted
    {
        static constexpr PackMode MODE = PackMode::Encrypted;
    };
    struct Signed
    {
        static constexpr PackMode MODE = PackMode::Signed;
    };

    // One archive holding the round-trip files, written into a fresh TempDir as mode says.
    struct PackFixture
    {
        TempDir               Dir;
        std::filesystem::path Archive = Dir.Path() / "Game.hpak";
        PackMode              Mode;

        const std::vector<std::pair<std::string, std::string>> Files = {
            { "Empty.txt", "" },
            { "One.bin", "x" },
            { "Data/Exact.bin", Pattern(FS::PACK_CHUNK_SIZE, 1) },
            { "Data/Multi.bin", Pattern(FS::PACK_CHUNK_SIZE * 3 + 17, 2) },
            { UTF8_NAME, Pattern(1000, 3) }, // UTF-8 name
        };

        explicit PackFixture(PackMode mode = PackMode::Plain)
            : Mode(mode)
        {
            PackWriter writer;
            int        index = 0;
            for (const auto& [path, content] : Files)
            {
                writer.Add(path, Dir.WriteFile("sources/" + std::to_string(index++) + ".src", content));
            }
            switch (Mode)
            {
                case PackMode::Plain: REQUIRE(writer.Write(Archive)); break;
                case PackMode::Encrypted: REQUIRE(writer.Write(Archive, MakeKey())); break;
                case PackMode::Signed: REQUIRE(writer.Write(Archive, TestSecrets())); break;
            }
        }

        // The archive, opened as it was written.
        [[nodiscard]] std::shared_ptr<const PackArchive> Open() const
        {
            switch (Mode)
            {
                case PackMode::Encrypted: return PackArchive::Open(Archive, MakeKey());
                case PackMode::Signed: return PackArchive::Open(Archive, TestSecrets().Keys);
                default: return PackArchive::Open(Archive);
            }
        }
    };
}

TEST_CASE_TEMPLATE("PackArchive - every file reads back byte for byte, whole and in pieces", Mode, Plain, Encrypted,
                   Signed)
{
    PackFixture fixture(Mode::MODE);
    const std::shared_ptr<const PackArchive> archive = fixture.Open();
    REQUIRE(archive != nullptr);
    CHECK(archive->List().size() == fixture.Files.size());
    CHECK_FALSE(std::filesystem::exists(fixture.Archive.string() + ".tmp"));

    for (const auto& [path, content] : fixture.Files)
    {
        CAPTURE(path);
        const FS::PackEntry* entry = archive->Find(path);
        REQUIRE(entry != nullptr);
        CHECK(entry->Path == path);
        CHECK(entry->Size == content.size());

        const std::optional<std::vector<std::byte>> whole = archive->Read(path);
        REQUIRE(whole.has_value());
        CHECK(ToString(*whole) == content);

        std::unique_ptr<FS::FileReader> reader = archive->OpenReader(path);
        REQUIRE(reader != nullptr);
        CHECK(reader->GetSize() == content.size());
        std::string             pieces;
        std::vector<std::byte>  buffer(7000);
        while (true)
        {
            const std::optional<size_t> count = reader->Read(buffer);
            REQUIRE(count.has_value());
            if (*count == 0)
            {
                break;
            }
            pieces.append(reinterpret_cast<const char*>(buffer.data()), *count);
        }
        CHECK(pieces == content);
        CHECK(reader->Tell() == content.size());
        CHECK_FALSE(reader->Seek(content.size() + 1));
        if (!content.empty())
        {
            REQUIRE(reader->Seek(content.size() - 1));
            REQUIRE(reader->Read(buffer) == std::optional<size_t>(1));
            CHECK(static_cast<char>(buffer[0]) == content.back());
        }
    }
}

TEST_CASE_TEMPLATE("PackArchive - entries are sorted, chunks are numbered across it, and a reader keeps it alive",
                   Mode, Plain, Encrypted, Signed)
{
    PackFixture fixture(Mode::MODE);
    std::unique_ptr<FS::FileReader> reader;
    {
        const std::shared_ptr<const PackArchive> archive = fixture.Open();
        REQUIRE(archive != nullptr);
        const std::vector<FS::PackEntry>& entries = archive->List();
        std::vector<std::string>          paths;
        uint64_t                          chunk = 0;
        for (const FS::PackEntry& entry : entries)
        {
            paths.push_back(entry.Path);
            CHECK(entry.FirstChunk == chunk);
            chunk += (entry.Size + FS::PACK_CHUNK_SIZE - 1) / FS::PACK_CHUNK_SIZE;
        }
        CHECK(paths == std::vector<std::string>{ "Data/Exact.bin", "Data/Multi.bin", "Empty.txt", "One.bin",
                                                 UTF8_NAME });
        CHECK(chunk == 1 + 4 + 0 + 1 + 1);
        reader = archive->OpenReader("One.bin");
    }
    REQUIRE(reader != nullptr); // the archive itself is gone; the reader keeps its mapping
    std::vector<std::byte> buffer(4);
    CHECK(reader->Read(buffer) == std::optional<size_t>(1));
    CHECK(static_cast<char>(buffer[0]) == 'x');
}

TEST_CASE_TEMPLATE("PackArchive - lookup ignores case and folds separators, '.', '..' and repeated slashes",
                   Mode, Plain, Encrypted, Signed)
{
    PackFixture fixture(Mode::MODE);
    const std::shared_ptr<const PackArchive> archive = fixture.Open();
    REQUIRE(archive != nullptr);
    const FS::PackEntry* multi = archive->Find("Data/Multi.bin");
    REQUIRE(multi != nullptr);

    for (const char* spelling : { "data/multi.BIN", "Data\\Multi.bin", "Data//Multi.bin", "./Data/./Multi.bin",
                                  "Other/../Data/Multi.bin", "Data/Sub/../Multi.bin" })
    {
        CAPTURE(spelling);
        CHECK(archive->Find(spelling) == multi);
    }
    CHECK(archive->Find(UTF8_NAME) != nullptr);
    for (const char* outside : { "../Data/Multi.bin", "Data/../../Data/Multi.bin", "/Data/Multi.bin",
                                 "C:/Data/Multi.bin", "assets://Data/Multi.bin", "", ".", "Data/Missing.bin" })
    {
        CAPTURE(outside);
        CHECK(archive->Find(outside) == nullptr);
        CHECK_FALSE(archive->Read(outside).has_value());
        CHECK(archive->OpenReader(outside) == nullptr);
    }
    CHECK(FS::MakePackKey("A\\B//./C/../D.TXT") == std::optional<std::string>("a/b/d.txt"));
}

TEST_CASE("PackWriter - equal input gives equal bytes, whatever order it was added in")
{
    TempDir dir;
    const auto a = dir.WriteFile("a.src", Pattern(70000, 4));
    const auto b = dir.WriteFile("b.src", "bee");

    PackWriter first;
    first.Add("Scripts/B.lua", b);
    first.Add("Scenes/A.yaml", a);
    PackWriter second;
    second.Add("Scenes/A.yaml", a);
    second.Add("Scripts/B.lua", b);
    REQUIRE(first.Write(dir.Path() / "first.hpak"));
    REQUIRE(second.Write(dir.Path() / "second.hpak"));
    CHECK(ReadWhole(dir.Path() / "first.hpak") == ReadWhole(dir.Path() / "second.hpak"));

    // Writing again replaces the archive.
    PackWriter third;
    third.Add("Only.txt", b);
    REQUIRE(third.Write(dir.Path() / "first.hpak"));
    const auto replaced = PackArchive::Open(dir.Path() / "first.hpak");
    REQUIRE(replaced != nullptr);
    CHECK(replaced->List().size() == 1);
}

TEST_CASE("PackWriter - a bad path, a case clash, a file that is also a folder, or a bad source write nothing")
{
    TempDir dir;
    const auto source = dir.WriteFile("a.src", "a");
    const auto target = dir.Path() / "Game.hpak";
    const std::string before = "an old archive";
    Overwrite(target, before);

    SUBCASE("two paths equal ignoring case")
    {
        PackWriter writer;
        writer.Add("Scenes/Level.yaml", source);
        writer.Add("scenes\\LEVEL.yaml", source);
        CHECK_FALSE(writer.Write(target));
    }
    SUBCASE("a path out of the root")
    {
        PackWriter writer;
        writer.Add("../Level.yaml", source);
        CHECK_FALSE(writer.Write(target));
    }
    SUBCASE("a file that is also a folder, with keys sorting between them")
    {
        PackWriter writer;
        writer.Add("Scenes", source);
        writer.Add("Scenes-old.yaml", source);
        writer.Add("Scenes.yaml", source);
        writer.Add("scenes/Level.yaml", source);
        CHECK_FALSE(writer.Write(target));
    }
    SUBCASE("a file that is also a deeper folder")
    {
        PackWriter writer;
        writer.Add("A/b", source);
        writer.Add("a/B/c/d.yaml", source);
        CHECK_FALSE(writer.Write(target));
    }
    SUBCASE("a missing source")
    {
        PackWriter writer;
        writer.Add("Level.yaml", source);
        writer.Add("Missing.yaml", dir.Path() / "missing.src");
        CHECK_FALSE(writer.Write(target));
    }
    CHECK(ReadWhole(target) == before);
    CHECK_FALSE(std::filesystem::exists(target.string() + ".tmp"));
}

TEST_CASE("PackWriter - names that only share a beginning with a file are not inside it")
{
    TempDir dir;
    const auto source = dir.WriteFile("a.src", "a");
    PackWriter writer;
    writer.Add("Scenes", source);
    writer.Add("Scenes.yaml", source);
    writer.Add("Scenes-old/Level.yaml", source);
    writer.Add("Scenesx/Level.yaml", source);
    REQUIRE(writer.Write(dir.Path() / "Game.hpak"));
    const auto archive = PackArchive::Open(dir.Path() / "Game.hpak");
    REQUIRE(archive != nullptr);
    CHECK(archive->List().size() == 4);
}

TEST_CASE("PackArchive - a truncated, foreign or out-of-range archive fails to open")
{
    PackFixture fixture;
    const std::string good = ReadWhole(fixture.Archive);
    REQUIRE(good.size() > FS::PACK_HEADER_SIZE);
    uint64_t tableOffset = 0;
    std::memcpy(&tableOffset, good.data() + 16, sizeof(tableOffset));
    REQUIRE(tableOffset > FS::PACK_HEADER_SIZE);
    REQUIRE(tableOffset < good.size());
    const auto broken = fixture.Dir.Path() / "Broken.hpak";

    std::vector<std::pair<std::string, std::string>> cases;
    cases.emplace_back("empty", "");
    cases.emplace_back("shorter than a header", good.substr(0, 20));
    cases.emplace_back("header only", good.substr(0, FS::PACK_HEADER_SIZE));
    cases.emplace_back("cut in the data", good.substr(0, static_cast<size_t>(tableOffset) - 10));
    cases.emplace_back("cut in the table", good.substr(0, good.size() - 3));
    cases.emplace_back("a byte too many", good + "!");
    {
        std::string bytes = good;
        bytes[0]          = 'X';
        cases.emplace_back("wrong magic", bytes);
    }
    {
        std::string bytes = good;
        Poke<uint32_t>(bytes, 4, FS::PACK_VERSION + 1);
        cases.emplace_back("wrong version", bytes);
    }
    {
        std::string bytes = good;
        Poke<uint32_t>(bytes, 8, 4);
        cases.emplace_back("unknown flag", bytes);
    }
    {
        std::string bytes = good;
        Poke<uint32_t>(bytes, 8, FS::PACK_FLAG_SIGNED);
        cases.emplace_back("signed but not encrypted", bytes);
    }
    {
        std::string bytes = good;
        Poke<uint32_t>(bytes, 8, FS::PACK_FLAG_ENCRYPTED);
        cases.emplace_back("marked encrypted, opened with no key", bytes);
    }
    {
        std::string bytes = good;
        Poke<uint64_t>(bytes, 16, good.size() + 100);
        cases.emplace_back("table offset past the end", bytes);
    }
    {
        std::string bytes = good;
        Poke<uint32_t>(bytes, static_cast<size_t>(tableOffset), 0xFFFFFFFF);
        cases.emplace_back("entry count too large", bytes);
    }
    {
        // The first entry: u16 length, path, then size, offset and first chunk.
        const size_t entry  = static_cast<size_t>(tableOffset) + 4;
        uint16_t     length = 0;
        std::memcpy(&length, good.data() + entry, sizeof(length));
        const size_t sizeAt   = entry + 2 + length;
        const size_t offsetAt = sizeAt + 8;
        const size_t chunkAt  = offsetAt + 8;

        std::string bytes = good;
        Poke<uint64_t>(bytes, offsetAt, ~uint64_t{ 0 } - 4);
        cases.emplace_back("entry offset out of range", bytes);

        bytes = good;
        Poke<uint64_t>(bytes, sizeAt, ~uint64_t{ 0 });
        cases.emplace_back("entry size out of range", bytes);

        bytes = good;
        Poke<uint64_t>(bytes, offsetAt, 3);
        cases.emplace_back("entry inside the header", bytes);

        bytes = good;
        Poke<uint64_t>(bytes, chunkAt, 9);
        cases.emplace_back("chunks out of order", bytes);

        bytes = good;
        Poke<uint16_t>(bytes, entry, 0xFFFF);
        cases.emplace_back("path length past the table", bytes);
    }

    for (const auto& [name, bytes] : cases)
    {
        CAPTURE(name);
        Overwrite(broken, bytes);
        CHECK(PackArchive::Open(broken) == nullptr);
    }
    CHECK(PackArchive::Open(fixture.Dir.Path() / "Missing.hpak") == nullptr);
    Overwrite(broken, good);
    CHECK(PackArchive::Open(broken) != nullptr); // the same bytes, untouched, open
}

TEST_CASE_TEMPLATE("PackArchive - threads reading at once each get the right bytes", Mode, Plain, Encrypted, Signed)
{
    PackFixture fixture(Mode::MODE);
    const std::shared_ptr<const PackArchive> archive = fixture.Open();
    REQUIRE(archive != nullptr);

    constexpr int     THREADS = 8;
    std::vector<int>  failures(THREADS, 0);
    std::vector<std::thread> threads;
    for (int t = 0; t < THREADS; ++t)
    {
        threads.emplace_back([&, t]
        {
            for (int round = 0; round < 20; ++round)
            {
                for (const auto& [path, content] : fixture.Files)
                {
                    const auto whole = archive->Read(path);
                    if (!whole || ToString(*whole) != content)
                    {
                        ++failures[t];
                    }
                    std::unique_ptr<FS::FileReader> reader = archive->OpenReader(path);
                    std::string                     bytes(content.size(), '\0');
                    const auto count = reader ? reader->Read(std::as_writable_bytes(std::span(bytes)))
                                              : std::optional<size_t>{};
                    if (!count || *count != content.size() || bytes != content)
                    {
                        ++failures[t];
                    }
                }
            }
        });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    CHECK(failures == std::vector<int>(THREADS, 0));
}

TEST_CASE_TEMPLATE("PackWriter - an archive that is open cannot be replaced, and stays as it was",
                   Mode, Plain, Encrypted, Signed)
{
    PackFixture fixture(Mode::MODE);
    const std::string                        before  = ReadWhole(fixture.Archive);
    const std::shared_ptr<const PackArchive> archive = fixture.Open();
    REQUIRE(archive != nullptr);

    PackWriter writer;
    writer.Add("Other.txt", fixture.Dir.WriteFile("other.src", "other"));
    CHECK_FALSE(writer.Write(fixture.Archive));
    CHECK(ReadWhole(fixture.Archive) == before);
    CHECK_FALSE(std::filesystem::exists(fixture.Archive.string() + ".tmp"));
    CHECK(archive->Read("One.bin").has_value()); // the open archive still reads
}

namespace
{
    // Counts the errors logged while it lives.
    class ErrorCount
    {
    public:
        ErrorCount()
            : m_Sink(EngineLogger::Logger::Instance().AddSink(
                  [this](EngineLogger::LogLevel level, const std::string& message) {
                if (level == EngineLogger::LogLevel::Error)
                {
                    const std::lock_guard lock(m_Mutex);
                    m_Last = message;
                    ++m_Count;
                }
            }))
        {
        }
        ~ErrorCount() { EngineLogger::Logger::Instance().RemoveSink(m_Sink); }
        ErrorCount(const ErrorCount&)            = delete;
        ErrorCount& operator=(const ErrorCount&) = delete;

        // The errors since the last call.
        int Take() { return m_Count.exchange(0); }

        // The last error logged.
        std::string Last()
        {
            const std::lock_guard lock(m_Mutex);
            return m_Last;
        }

    private:
        std::mutex       m_Mutex;
        std::string      m_Last;
        std::atomic<int> m_Count{ 0 };
        int              m_Sink = 0;
    };
}

TEST_CASE("PackArchive - an encrypted archive shows no file name or text")
{
    TempDir                   dir;
    const std::string         secretName = "Scenes/SecretLevel.yaml";
    const std::string         secretText = "player_health: 100 # the boss hides behind the waterfall";
    PackWriter                writer;
    writer.Add(secretName, dir.WriteFile("level.src", secretText));
    writer.Add("Scripts/Boss.lua", dir.WriteFile("boss.src", std::string(200000, 'a') + secretText));
    REQUIRE(writer.Write(dir.Path() / "plain.hpak"));
    REQUIRE(writer.Write(dir.Path() / "sealed.hpak", MakeKey()));

    const std::string plain  = ReadWhole(dir.Path() / "plain.hpak");
    const std::string sealed = ReadWhole(dir.Path() / "sealed.hpak");
    CHECK(plain.find("SecretLevel") != std::string::npos); // the check below would see them
    CHECK(plain.find("waterfall") != std::string::npos);
    for (const char* needle :
         { "SecretLevel", "Scenes", "Boss.lua", "Scripts", "waterfall", "player_health", "aaaaaaaa" })
    {
        CAPTURE(needle);
        CHECK(sealed.find(needle) == std::string::npos);
    }

    const auto archive = PackArchive::Open(dir.Path() / "sealed.hpak", MakeKey());
    REQUIRE(archive != nullptr);
    CHECK(ToString(*archive->Read(secretName)) == secretText);

    // A second encrypted write of the same input picks a new archive ID, so its bytes differ.
    REQUIRE(writer.Write(dir.Path() / "again.hpak", MakeKey()));
    CHECK(ReadWhole(dir.Path() / "again.hpak") != sealed);
    CHECK(PackArchive::Open(dir.Path() / "again.hpak", MakeKey()) != nullptr);
}

TEST_CASE("PackArchive - a changed header, table or data byte, swapped chunks or a wrong key fail with a log")
{
    PackFixture       fixture(PackMode::Encrypted);
    const std::string good = ReadWhole(fixture.Archive);
    uint64_t          tableOffset = 0;
    std::memcpy(&tableOffset, good.data() + 16, sizeof(tableOffset));
    const auto broken = fixture.Dir.Path() / "Broken.hpak";

    uint64_t exactOffset = 0, multiOffset = 0;
    {
        const auto archive = fixture.Open();
        REQUIRE(archive != nullptr);
        exactOffset = archive->Find("Data/Exact.bin")->Offset;
        multiOffset = archive->Find("Data/Multi.bin")->Offset;
    }

    ErrorCount errors;
    SUBCASE("the archive refuses to open")
    {
        std::vector<std::pair<std::string, std::string>> cases;
        const auto flip = [&](const char* name, size_t offset)
        {
            std::string bytes = good;
            bytes[offset]     = static_cast<char>(bytes[offset] ^ 0x01);
            cases.emplace_back(name, bytes);
        };
        flip("version", 4);
        flip("flags", 8);
        flip("reserved", 12);
        flip("table offset", 16);
        flip("table size", 24);
        flip("archive ID, first byte", 32);
        flip("archive ID, last byte", FS::PACK_HEADER_SIZE - 1);
        flip("table, first byte", static_cast<size_t>(tableOffset));
        flip("table, middle", static_cast<size_t>(tableOffset + (good.size() - tableOffset) / 2));
        flip("table, its tag", good.size() - 1);
        cases.emplace_back("cut in the table", good.substr(0, good.size() - 1));

        for (const auto& [name, bytes] : cases)
        {
            CAPTURE(name);
            Overwrite(broken, bytes);
            CHECK(PackArchive::Open(broken, MakeKey()) == nullptr);
            CHECK(errors.Take() >= 1);
        }

        Overwrite(broken, good);
        CHECK(PackArchive::Open(broken, MakeKey(2)) == nullptr); // a wrong key
        CHECK(errors.Take() == 1);
        CHECK(PackArchive::Open(broken) == nullptr); // no key
        CHECK(errors.Take() == 1);

        PackFixture plain;
        CHECK(PackArchive::Open(plain.Archive, MakeKey()) == nullptr); // a key for a plain archive
        CHECK(errors.Take() == 1);

        CHECK(PackArchive::Open(broken, MakeKey()) != nullptr); // the same bytes, untouched, open
        CHECK(errors.Take() == 0);
    }
    SUBCASE("a changed data byte fails the chunk holding it, and only that chunk")
    {
        std::string bytes = good;
        const size_t at   = static_cast<size_t>(multiOffset + 2 * FS::PACK_CHUNK_SIZE + 5);
        bytes[at]         = static_cast<char>(bytes[at] ^ 0x80);
        Overwrite(broken, bytes);
        const auto archive = PackArchive::Open(broken, MakeKey());
        REQUIRE(archive != nullptr);
        CHECK(errors.Take() == 0);

        CHECK_FALSE(archive->Read("Data/Multi.bin").has_value());
        CHECK(errors.Take() == 1);

        const auto reader = archive->OpenReader("Data/Multi.bin");
        REQUIRE(reader != nullptr);
        std::vector<std::byte> piece(100);
        CHECK(reader->Read(piece) == piece.size()); // chunk 0 is intact
        REQUIRE(reader->Seek(2 * FS::PACK_CHUNK_SIZE));
        CHECK_FALSE(reader->Read(piece).has_value());
        CHECK(errors.Take() == 1);
        CHECK(reader->Tell() == 2 * FS::PACK_CHUNK_SIZE);

        // A read that crosses into the bad chunk fails whole and leaves the cursor where it was.
        std::vector<std::byte> across(200000);
        REQUIRE(reader->Seek(65000));
        CHECK_FALSE(reader->Read(across).has_value());
        CHECK(errors.Take() == 1);
        CHECK(reader->Tell() == 65000);

        CHECK(archive->Read("Data/Exact.bin").has_value()); // other files still read
        CHECK(errors.Take() == 0);
    }
    SUBCASE("two swapped chunks fail, within a file and across files")
    {
        const auto swap = [&](uint64_t a, uint64_t b)
        {
            std::string bytes = good;
            for (uint64_t i = 0; i < FS::PACK_CHUNK_SIZE; ++i)
            {
                std::swap(bytes[static_cast<size_t>(a + i)], bytes[static_cast<size_t>(b + i)]);
            }
            return bytes;
        };

        Overwrite(broken, swap(multiOffset, multiOffset + FS::PACK_CHUNK_SIZE));
        auto archive = PackArchive::Open(broken, MakeKey());
        REQUIRE(archive != nullptr);
        CHECK_FALSE(archive->Read("Data/Multi.bin").has_value());
        CHECK(errors.Take() == 1);
        archive.reset();

        Overwrite(broken, swap(exactOffset, multiOffset));
        archive = PackArchive::Open(broken, MakeKey());
        REQUIRE(archive != nullptr);
        CHECK_FALSE(archive->Read("Data/Exact.bin").has_value());
        CHECK_FALSE(archive->Read("Data/Multi.bin").has_value());
        CHECK(errors.Take() == 2);
    }
}

namespace
{
    // good, an archive encrypted with MakeKey(), with its table decrypted, changed by change and sealed
    // again with the right key, its header's table size updated; associatedData changes the header the
    // table is sealed with (the real one by default).
    std::string Reseal(const std::string& good, const std::function<void(std::vector<std::byte>&)>& change,
                       const std::function<void(std::vector<std::byte>&)>& associatedData = {})
    {
        const auto bytes = std::as_bytes(std::span(good));
        uint64_t   tableOffset = 0;
        std::memcpy(&tableOffset, good.data() + 16, sizeof(tableOffset));

        // The archive's own key and the table nonce, as Docs/Assets.md defines them.
        const std::string      label = "HPAK archive key";
        std::vector<std::byte> message(label.size());
        std::memcpy(message.data(), label.data(), label.size());
        const auto id = bytes.subspan(FS::PACK_HEADER_SIZE - FS::PACK_ID_SIZE, FS::PACK_ID_SIZE);
        message.insert(message.end(), id.begin(), id.end());
        const auto archiveKey = FS::Crypto::HmacSha256(MakeKey(), message);
        REQUIRE(archiveKey);
        std::array<std::byte, 12> nonce{};
        nonce[0] = std::byte{ 1 };

        std::vector<std::byte> header(bytes.begin(), bytes.begin() + FS::PACK_HEADER_SIZE);
        auto table = FS::Crypto::AesGcmDecrypt(*archiveKey, nonce, header, bytes.subspan(tableOffset));
        REQUIRE(table);
        change(*table);

        std::string out = good.substr(0, static_cast<size_t>(tableOffset));
        Poke<uint64_t>(out, 24, table->size() + FS::PACK_TAG_SIZE);
        const auto written = std::as_bytes(std::span(out));
        header.assign(written.begin(), written.begin() + FS::PACK_HEADER_SIZE);
        if (associatedData)
        {
            associatedData(header);
        }
        const auto sealed = FS::Crypto::AesGcmEncrypt(*archiveKey, nonce, header, *table);
        REQUIRE(sealed);
        out.append(reinterpret_cast<const char*>(sealed->data()), sealed->size());
        return out;
    }
}

TEST_CASE("PackArchive - a table sealed with the right key is still checked, and sealed with its header")
{
    PackFixture       fixture(PackMode::Encrypted);
    const std::string good   = ReadWhole(fixture.Archive);
    const auto        broken = fixture.Dir.Path() / "Broken.hpak";
    ErrorCount        errors;

    // The first entry: u16 length, path, then size, offset and first chunk.
    const auto firstEntry = [](std::vector<std::byte>& table)
    {
        uint16_t length = 0;
        std::memcpy(&length, table.data() + 4, sizeof(length));
        return size_t{ 4 } + 2 + length;
    };
    const auto poke = [](std::vector<std::byte>& table, size_t at, uint64_t value)
    { std::memcpy(table.data() + at, &value, sizeof(value)); };

    Overwrite(broken, Reseal(good, [](std::vector<std::byte>&) {}));
    REQUIRE(PackArchive::Open(broken, MakeKey()) != nullptr); // resealed unchanged, it opens
    CHECK(errors.Take() == 0);

    std::vector<std::pair<std::string, std::string>> cases;
    cases.emplace_back("chunks out of order", Reseal(good, [&](std::vector<std::byte>& table)
                                                     { poke(table, firstEntry(table) + 16, 9); }));
    cases.emplace_back("data outside the data area",
                       Reseal(good, [&](std::vector<std::byte>& table)
                              { poke(table, firstEntry(table) + 8, ~uint64_t{ 0 } - 4); }));
    cases.emplace_back("a tag missing", Reseal(good, [](std::vector<std::byte>& table)
                                               { table.resize(table.size() - FS::PACK_TAG_SIZE); }));
    cases.emplace_back("a tag too many", Reseal(good, [](std::vector<std::byte>& table)
                                                { table.resize(table.size() + FS::PACK_TAG_SIZE); }));
    cases.emplace_back("sealed with another header", Reseal(good, [](std::vector<std::byte>&) {},
                                                            [](std::vector<std::byte>& header)
                                                            { header[12] = std::byte{ 1 }; }));
    for (const auto& [name, bytes] : cases)
    {
        CAPTURE(name);
        Overwrite(broken, bytes);
        CHECK(PackArchive::Open(broken, MakeKey()) == nullptr);
        CHECK(errors.Take() == 1);
    }
}

namespace
{
    // good, an encrypted archive (signed when it ends with a signature), with the data of chunk index
    // replaced by plain sealed with the archive's own key, its tag put in the table and the table
    // sealed again: all an attacker holding the encryption key can do. The old signature is kept.
    std::string ForgeChunk(const std::string& good, const FS::PackKey& key, uint64_t index, uint64_t offset,
                           const std::string& plain, uint64_t chunkCount)
    {
        const auto bytes = std::as_bytes(std::span(good));
        uint64_t   tableOffset = 0, tableSize = 0;
        std::memcpy(&tableOffset, good.data() + 16, sizeof(tableOffset));
        std::memcpy(&tableSize, good.data() + 24, sizeof(tableSize));

        const std::string      label = "HPAK archive key";
        std::vector<std::byte> message(label.size());
        std::memcpy(message.data(), label.data(), label.size());
        const auto id = bytes.subspan(FS::PACK_HEADER_SIZE - FS::PACK_ID_SIZE, FS::PACK_ID_SIZE);
        message.insert(message.end(), id.begin(), id.end());
        const auto archiveKey = FS::Crypto::HmacSha256(key, message);
        REQUIRE(archiveKey);
        std::array<std::byte, 12> tableNonce{};
        tableNonce[0] = std::byte{ 1 };
        std::array<std::byte, 12> chunkNonce{};
        std::memcpy(chunkNonce.data() + 4, &index, sizeof(index));

        const std::vector<std::byte> header(bytes.begin(), bytes.begin() + FS::PACK_HEADER_SIZE);
        auto table = FS::Crypto::AesGcmDecrypt(*archiveKey, tableNonce, header, bytes.subspan(tableOffset, tableSize));
        REQUIRE(table);
        const auto sealed = FS::Crypto::AesGcmEncrypt(*archiveKey, chunkNonce, {}, std::as_bytes(std::span(plain)));
        REQUIRE(sealed);
        const size_t tags = table->size() - static_cast<size_t>(chunkCount) * FS::PACK_TAG_SIZE;
        std::memcpy(table->data() + tags + index * FS::PACK_TAG_SIZE, sealed->data() + plain.size(), FS::PACK_TAG_SIZE);
        const auto resealed = FS::Crypto::AesGcmEncrypt(*archiveKey, tableNonce, header, *table);
        REQUIRE(resealed);

        std::string out = good;
        std::memcpy(out.data() + offset, sealed->data(), plain.size());
        std::memcpy(out.data() + tableOffset, resealed->data(), resealed->size());
        return out;
    }
}

TEST_CASE("PackArchive - a chunk resealed with the right key is read if unsigned, refused if signed")
{
    for (const PackMode mode : { PackMode::Encrypted, PackMode::Signed })
    {
        CAPTURE(static_cast<int>(mode));
        PackFixture       fixture(mode);
        const std::string good = ReadWhole(fixture.Archive);
        uint64_t          index = 0, offset = 0, chunks = 0;
        {
            const auto archive = fixture.Open();
            REQUIRE(archive != nullptr);
            index  = archive->Find("One.bin")->FirstChunk;
            offset = archive->Find("One.bin")->Offset;
            for (const FS::PackEntry& entry : archive->List())
            {
                chunks += (entry.Size + FS::PACK_CHUNK_SIZE - 1) / FS::PACK_CHUNK_SIZE;
            }
        }
        const FS::PackKey& key = mode == PackMode::Signed ? TestSecrets().Keys.Encryption : MakeKey();
        Overwrite(fixture.Archive, ForgeChunk(good, key, index, offset, "y", chunks));

        ErrorCount errors;
        const auto archive = fixture.Open();
        if (mode == PackMode::Encrypted)
        {
            // What signing is for: the encryption key alone is enough to change the content.
            REQUIRE(archive != nullptr);
            CHECK(ToString(*archive->Read("One.bin")) == "y");
            CHECK(errors.Take() == 0);
        }
        else
        {
            CHECK(archive == nullptr); // its tag no longer matches the signed table
            CHECK(errors.Take() == 1);
            CHECK(errors.Last().find("signature does not match") != std::string::npos);
        }
    }
}

TEST_CASE("PackArchive - an archive rebuilt with the right encryption key and another signing key is refused")
{
    PackFixture fixture(PackMode::Signed);
    REQUIRE(fixture.Open() != nullptr);

    std::optional<FS::PackSecrets> other = FS::GeneratePackSecrets();
    REQUIRE(other);
    other->Keys.Encryption = TestSecrets().Keys.Encryption; // only the signing key differs
    PackWriter writer;
    writer.Add("One.bin", fixture.Dir.WriteFile("forged.src", "forged"));
    REQUIRE(writer.Write(fixture.Archive, *other));

    ErrorCount errors;
    CHECK(PackArchive::Open(fixture.Archive, TestSecrets().Keys) == nullptr);
    CHECK(errors.Take() == 1);
    CHECK(errors.Last().find("signature does not match") != std::string::npos);
    CHECK(PackArchive::Open(fixture.Archive, other->Keys) != nullptr); // its own public key accepts it
}

TEST_CASE("PackArchive - a signed archive needs its PackKeys, and PackKeys need a signed archive")
{
    PackFixture signedFixture(PackMode::Signed);
    PackFixture encryptedFixture(PackMode::Encrypted);
    PackFixture plainFixture(PackMode::Plain);
    ErrorCount  errors;

    CHECK(PackArchive::Open(signedFixture.Archive) == nullptr);
    CHECK(PackArchive::Open(signedFixture.Archive, TestSecrets().Keys.Encryption) == nullptr); // unchecked signature
    FS::PackKeys unsignedKeys;
    unsignedKeys.Encryption   = MakeKey();
    unsignedKeys.Verification = TestSecrets().Keys.Verification;
    CHECK(PackArchive::Open(encryptedFixture.Archive, unsignedKeys) == nullptr); // unsigned
    CHECK(PackArchive::Open(plainFixture.Archive, TestSecrets().Keys) == nullptr);
    CHECK(errors.Take() == 4);

    // A wrong encryption key with the right public key: the signature passes, the table does not.
    FS::PackKeys wrongEncryption;
    wrongEncryption.Encryption   = MakeKey(7);
    wrongEncryption.Verification = TestSecrets().Keys.Verification;
    CHECK(PackArchive::Open(signedFixture.Archive, wrongEncryption) == nullptr);
    CHECK(errors.Take() == 1);
}

TEST_CASE("PackArchive - a changed header, table or signature byte of a signed archive fails at open")
{
    PackFixture       fixture(PackMode::Signed);
    const std::string good = ReadWhole(fixture.Archive);
    uint64_t          tableOffset = 0;
    std::memcpy(&tableOffset, good.data() + 16, sizeof(tableOffset));
    ErrorCount errors;

    for (const size_t at : { size_t{ 40 }, static_cast<size_t>(tableOffset) + 3, good.size() - 1,
                             good.size() - FS::PACK_SIGNATURE_SIZE })
    {
        CAPTURE(at);
        std::string bytes = good;
        bytes[at]         = static_cast<char>(bytes[at] ^ 0x01);
        Overwrite(fixture.Archive, bytes);
        CHECK(fixture.Open() == nullptr);
        CHECK(errors.Take() == 1);
        CHECK(errors.Last().find("signature does not match") != std::string::npos); // checked before decrypting
    }
    Overwrite(fixture.Archive, good.substr(0, good.size() - 1)); // a signature byte short
    CHECK(fixture.Open() == nullptr);
    CHECK(errors.Take() == 1);
    Overwrite(fixture.Archive, good);
    CHECK(fixture.Open() != nullptr);
}

TEST_CASE("GeneratePackSecrets - fresh keys each time, and they sign and open an archive")
{
    const std::optional<FS::PackSecrets> first  = FS::GeneratePackSecrets();
    const std::optional<FS::PackSecrets> second = FS::GeneratePackSecrets();
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first->Keys.Encryption != second->Keys.Encryption);
    CHECK(first->Keys.Verification != second->Keys.Verification);
    CHECK(first->Signing != second->Signing);
    CHECK(first->Keys.Encryption != FS::PackKey{});

    TempDir    dir;
    PackWriter writer;
    writer.Add("a.txt", dir.WriteFile("a.src", "text"));
    REQUIRE(writer.Write(dir.Path() / "a.hpak", *first));
    const auto archive = PackArchive::Open(dir.Path() / "a.hpak", first->Keys);
    REQUIRE(archive != nullptr);
    CHECK(ToString(*archive->Read("a.txt")) == "text");
}

namespace
{
    // good, an archive signed with TestSecrets(), with its table decrypted, changed by change, sealed and
    // signed again with the test's keys, its header's table size updated: a well-signed archive whose
    // table is whatever change makes it, so ParseTable is what judges it.
    std::string ResealAndSign(const std::string& good, const std::function<void(std::vector<std::byte>&)>& change)
    {
        const auto bytes = std::as_bytes(std::span(good));
        uint64_t   tableOffset = 0, tableSize = 0;
        std::memcpy(&tableOffset, good.data() + 16, sizeof(tableOffset));
        std::memcpy(&tableSize, good.data() + 24, sizeof(tableSize));

        const std::string      label = "HPAK archive key";
        std::vector<std::byte> message(label.size());
        std::memcpy(message.data(), label.data(), label.size());
        const auto id = bytes.subspan(FS::PACK_HEADER_SIZE - FS::PACK_ID_SIZE, FS::PACK_ID_SIZE);
        message.insert(message.end(), id.begin(), id.end());
        const auto archiveKey = FS::Crypto::HmacSha256(TestSecrets().Keys.Encryption, message);
        REQUIRE(archiveKey);
        std::array<std::byte, 12> nonce{};
        nonce[0] = std::byte{ 1 };

        std::vector<std::byte> header(bytes.begin(), bytes.begin() + FS::PACK_HEADER_SIZE);
        auto table = FS::Crypto::AesGcmDecrypt(*archiveKey, nonce, header, bytes.subspan(tableOffset, tableSize));
        REQUIRE(table);
        change(*table);

        std::string out = good.substr(0, static_cast<size_t>(tableOffset));
        Poke<uint64_t>(out, 24, table->size() + FS::PACK_TAG_SIZE);
        const auto written = std::as_bytes(std::span(out));
        header.assign(written.begin(), written.begin() + FS::PACK_HEADER_SIZE);
        const auto sealed = FS::Crypto::AesGcmEncrypt(*archiveKey, nonce, header, *table);
        REQUIRE(sealed);
        std::vector<std::byte> signedBytes = header;
        signedBytes.insert(signedBytes.end(), sealed->begin(), sealed->end());
        const auto signature = FS::Crypto::EcdsaSign(TestSecrets().Signing, signedBytes);
        REQUIRE(signature);
        out.append(reinterpret_cast<const char*>(sealed->data()), sealed->size());
        out.append(reinterpret_cast<const char*>(signature->data()), signature->size());
        return out;
    }
}

TEST_CASE("PackArchive - a signed table missing digests, or with a byte too many or too few, fails to open")
{
    PackFixture       fixture(PackMode::Signed);
    const std::string good = ReadWhole(fixture.Archive);
    uint64_t          chunks = 0;
    {
        const auto archive = fixture.Open();
        REQUIRE(archive != nullptr);
        for (const FS::PackEntry& entry : archive->List())
        {
            chunks += (entry.Size + FS::PACK_CHUNK_SIZE - 1) / FS::PACK_CHUNK_SIZE;
        }
    }
    REQUIRE(chunks > 0);
    ErrorCount errors;

    Overwrite(fixture.Archive, ResealAndSign(good, [](std::vector<std::byte>&) {}));
    REQUIRE(fixture.Open() != nullptr); // resigned unchanged, it opens
    CHECK(errors.Take() == 0);

    const size_t digests = static_cast<size_t>(chunks) * FS::PACK_DIGEST_SIZE;
    std::vector<std::pair<std::string, std::function<void(std::vector<std::byte>&)>>> cases;
    cases.emplace_back("no digests", [&](std::vector<std::byte>& table) { table.resize(table.size() - digests); });
    cases.emplace_back("a digest short",
                       [](std::vector<std::byte>& table) { table.resize(table.size() - FS::PACK_DIGEST_SIZE); });
    cases.emplace_back("a tag's worth too many",
                       [](std::vector<std::byte>& table) { table.resize(table.size() + FS::PACK_TAG_SIZE); });
    cases.emplace_back("one byte too many", [](std::vector<std::byte>& table) { table.push_back(std::byte{ 0 }); });
    for (const auto& [name, change] : cases)
    {
        CAPTURE(name);
        Overwrite(fixture.Archive, ResealAndSign(good, change));
        CHECK(fixture.Open() == nullptr);
        CHECK(errors.Take() == 1);
        CHECK(errors.Last().find("one tag and one digest per chunk") != std::string::npos);
    }
}

TEST_CASE("PackKeysBlob - keys round-trip; a blob of another size, magic or version is refused")
{
    const FS::PackSecrets  secrets = TestSecrets();
    const FS::PackKeysBlob blob    = FS::SerializePackKeys(secrets.Keys);
    CHECK(std::equal(FS::PACK_KEYS_BLOB_MAGIC.begin(), FS::PACK_KEYS_BLOB_MAGIC.end(), blob.Bytes.begin()));
    CHECK(blob.Bytes[4] == std::byte{ 1 }); // the version, little-endian
    CHECK(blob.Bytes[7] == std::byte{ 0 });

    const std::optional<FS::PackKeys> parsed = FS::ParsePackKeys(blob.Bytes);
    REQUIRE(parsed);
    CHECK(parsed->Encryption == secrets.Keys.Encryption);
    CHECK(parsed->Verification == secrets.Keys.Verification);

    const std::vector<std::byte> bytes(blob.Bytes.begin(), blob.Bytes.end());
    ErrorCount                   errors;
    CHECK_FALSE(FS::ParsePackKeys(std::span(bytes).first(bytes.size() - 1)));
    std::vector<std::byte> longer = bytes;
    longer.push_back(std::byte{ 0 });
    CHECK_FALSE(FS::ParsePackKeys(longer));
    std::vector<std::byte> magic = bytes;
    magic[0]                     = std::byte{ 'X' };
    CHECK_FALSE(FS::ParsePackKeys(magic));
    std::vector<std::byte> version = bytes;
    version[4]                     = std::byte{ 2 };
    CHECK_FALSE(FS::ParsePackKeys(version));
    CHECK_FALSE(FS::ParsePackKeys({}));
    CHECK(errors.Take() == 5); // one log each
}

TEST_CASE("PackKeysBlob - wipes its bytes when destroyed")
{
    // Destroyed in place in storage the test owns, so the bytes can be read after. Formally, reading
    // them is past the object's lifetime; it holds because the destructor is out of line in
    // FileSystem.dll and wipes with SecureZeroMemory, so no store can be elided.
    alignas(FS::PackKeysBlob) std::array<std::byte, sizeof(FS::PackKeysBlob)> storage{};
    auto* blob = new (storage.data()) FS::PackKeysBlob(FS::SerializePackKeys(TestSecrets().Keys));
    REQUIRE(std::any_of(blob->Bytes.begin(), blob->Bytes.end(), [](std::byte b) { return b != std::byte{ 0 }; }));
    blob->~PackKeysBlob();
    CHECK(std::all_of(storage.begin(), storage.end(), [](std::byte b) { return b == std::byte{ 0 }; }));
}
