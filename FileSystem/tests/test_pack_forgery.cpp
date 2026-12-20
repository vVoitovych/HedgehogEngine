#include "doctest/doctest/doctest.h"

#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/src/Crypto.hpp"
#include "Logger/api/Logger.hpp"
#include "test_helpers.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// What signing an archive defends against: an attacker who has extracted the encryption key from
// the game. A GCM tag authenticates a chunk only to someone without the key; with it, any chunk can
// be rewritten so that its tag stays the same. These tests make such a forgery and check that a
// signed archive refuses it.
namespace
{
    using Block = std::array<uint8_t, 16>;

    // Multiplication in GF(2^128) as GCM defines it (bit 0 is the top bit of byte 0).
    Block Multiply(const Block& x, const Block& y)
    {
        Block z{};
        Block v = y;
        for (int i = 0; i < 128; ++i)
        {
            if ((x[i / 8] & (0x80 >> (i % 8))) != 0)
            {
                for (size_t b = 0; b < 16; ++b)
                {
                    z[b] ^= v[b];
                }
            }
            const bool low = (v[15] & 1) != 0;
            for (size_t b = 15; b > 0; --b)
            {
                v[b] = static_cast<uint8_t>((v[b] >> 1) | (v[b - 1] << 7));
            }
            v[0] >>= 1;
            if (low)
            {
                v[0] ^= 0xE1;
            }
        }
        return z;
    }

    Block Power(Block base, uint64_t exponent)
    {
        Block result{};
        result[0] = 0x80; // one
        while (exponent != 0)
        {
            if ((exponent & 1) != 0)
            {
                result = Multiply(result, base);
            }
            base = Multiply(base, base);
            exponent >>= 1;
        }
        return result;
    }

    // GCM's hash key, H = AES(key, 0), from the archive's own key.
    Block HashKey(const FS::PackKey& archiveKey)
    {
        BCRYPT_KEY_HANDLE key = nullptr;
        REQUIRE(BCryptGenerateSymmetricKey(BCRYPT_AES_ECB_ALG_HANDLE, &key, nullptr, 0,
                                           reinterpret_cast<PUCHAR>(const_cast<std::byte*>(archiveKey.data())),
                                           static_cast<ULONG>(archiveKey.size()), 0) == 0);
        Block zero{};
        Block h{};
        ULONG written = 0;
        const NTSTATUS status = BCryptEncrypt(key, zero.data(), 16, nullptr, nullptr, 0, h.data(), 16, &written, 0);
        BCryptDestroyKey(key);
        REQUIRE(status == 0);
        return h;
    }

    FS::PackKey ArchiveKey(const std::string& archive, const FS::PackKey& key)
    {
        const std::string      label = "HPAK archive key";
        std::vector<std::byte> message(label.size() + FS::PACK_ID_SIZE);
        std::memcpy(message.data(), label.data(), label.size());
        std::memcpy(message.data() + label.size(), archive.data() + FS::PACK_HEADER_SIZE - FS::PACK_ID_SIZE,
                    FS::PACK_ID_SIZE);
        const auto derived = FS::Crypto::HmacSha256(key, message);
        REQUIRE(derived);
        FS::PackKey out{};
        std::memcpy(out.data(), derived->data(), out.size());
        return out;
    }

    // archive with the first 16 bytes of its first chunk (a full one, at offset) changed to text and
    // its last 16 bytes changed so that the chunk's GCM tag does not change. Nothing else is touched:
    // not the table, not the signature.
    std::string ForgeKeepingTag(std::string archive, const FS::PackKey& key, uint64_t offset,
                                const std::string& original, const std::string& text)
    {
        REQUIRE(text.size() == 16);
        constexpr uint64_t BLOCKS = FS::PACK_CHUNK_SIZE / 16; // GHASH: the blocks, then the length block
        const Block        h      = HashKey(ArchiveKey(archive, key));

        Block first{};
        for (size_t i = 0; i < 16; ++i)
        {
            first[i] = static_cast<uint8_t>(original[i] ^ text[i]); // a ciphertext change is a plaintext change
        }
        // first * H^(BLOCKS+1) + last * H^2 must stay 0, so last = first * H^(BLOCKS-1).
        const Block last = Multiply(first, Power(h, BLOCKS - 1));
        for (size_t i = 0; i < 16; ++i)
        {
            archive[offset + i] = static_cast<char>(archive[offset + i] ^ first[i]);
            archive[offset + FS::PACK_CHUNK_SIZE - 16 + i] =
                static_cast<char>(archive[offset + FS::PACK_CHUNK_SIZE - 16 + i] ^ last[i]);
        }
        return archive;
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

    // The errors logged while it lives.
    class ErrorLog
    {
    public:
        ErrorLog()
            : m_Sink(EngineLogger::Logger::Instance().AddSink(
                  [this](EngineLogger::LogLevel level, const std::string& message) {
                if (level == EngineLogger::LogLevel::Error)
                {
                    const std::lock_guard lock(m_Mutex);
                    m_Errors.push_back(message);
                }
            }))
        {
        }
        ~ErrorLog() { EngineLogger::Logger::Instance().RemoveSink(m_Sink); }
        ErrorLog(const ErrorLog&)            = delete;
        ErrorLog& operator=(const ErrorLog&) = delete;

        std::vector<std::string> Take()
        {
            const std::lock_guard lock(m_Mutex);
            return std::exchange(m_Errors, {});
        }

    private:
        std::mutex               m_Mutex;
        std::vector<std::string> m_Errors;
        int                      m_Sink = 0;
    };

    std::string Pattern(size_t size)
    {
        std::string bytes(size, '\0');
        for (size_t i = 0; i < size; ++i)
        {
            bytes[i] = static_cast<char>('a' + i % 26);
        }
        return bytes;
    }

    std::string ToString(const std::vector<std::byte>& bytes)
    {
        return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
}

TEST_CASE("PackArchive - a chunk forged to keep its GCM tag reads if only encrypted, not if signed")
{
    TempDir           dir;
    const std::string content = Pattern(FS::PACK_CHUNK_SIZE * 2);
    const std::string forged  = "os.execute('x')-";
    FS::PackWriter    writer;
    writer.Add("Scripts/Boss.lua", dir.WriteFile("boss.src", content));

    const std::optional<FS::PackSecrets> secrets = FS::GeneratePackSecrets();
    REQUIRE(secrets);
    const auto encrypted = dir.Path() / "encrypted.hpak";
    const auto signedArchive = dir.Path() / "signed.hpak";
    REQUIRE(writer.Write(encrypted, secrets->Keys.Encryption));
    REQUIRE(writer.Write(signedArchive, *secrets));

    uint64_t offset = 0;
    {
        const auto archive = FS::PackArchive::Open(encrypted, secrets->Keys.Encryption);
        REQUIRE(archive != nullptr);
        offset = archive->Find("Scripts/Boss.lua")->Offset;
    }
    ErrorLog errors;

    // Encrypted only: the forgery opens and reads, the attacker's text in place.
    Overwrite(encrypted, ForgeKeepingTag(ReadWhole(encrypted), secrets->Keys.Encryption, offset, content, forged));
    {
        const auto archive = FS::PackArchive::Open(encrypted, secrets->Keys.Encryption);
        REQUIRE(archive != nullptr);
        const auto read = archive->Read("Scripts/Boss.lua");
        REQUIRE(read.has_value());
        CHECK(ToString(*read).substr(0, 16) == forged);
        CHECK(errors.Take().empty());
    }

    // Signed: the archive opens (its header, table and signature are as written), but the chunk does not
    // match the digest the signed table holds.
    Overwrite(signedArchive,
              ForgeKeepingTag(ReadWhole(signedArchive), secrets->Keys.Encryption, offset, content, forged));
    const auto archive = FS::PackArchive::Open(signedArchive, secrets->Keys);
    REQUIRE(archive != nullptr);
    CHECK_FALSE(archive->Read("Scripts/Boss.lua").has_value());
    const std::vector<std::string> logged = errors.Take();
    REQUIRE(logged.size() == 1);
    CHECK(logged[0].find("does not match its signed digest") != std::string::npos);

    // The reader fails the same way, on the forged chunk only.
    const auto reader = archive->OpenReader("Scripts/Boss.lua");
    REQUIRE(reader != nullptr);
    std::vector<std::byte> buffer(16);
    CHECK_FALSE(reader->Read(buffer).has_value());
    CHECK(reader->Seek(FS::PACK_CHUNK_SIZE));
    CHECK(reader->Read(buffer).value_or(0) == 16);
    CHECK(errors.Take().size() == 1);
}

TEST_CASE("PackWriter - a signing key that does not match the public key writes nothing")
{
    TempDir    dir;
    FS::PackWriter writer;
    writer.Add("a.txt", dir.WriteFile("a.src", "text"));
    std::optional<FS::PackSecrets>       secrets = FS::GeneratePackSecrets();
    const std::optional<FS::PackSecrets> other   = FS::GeneratePackSecrets();
    REQUIRE(secrets);
    REQUIRE(other);
    secrets->Keys.Verification = other->Keys.Verification;

    ErrorLog errors;
    CHECK_FALSE(writer.Write(dir.Path() / "a.hpak", *secrets));
    CHECK_FALSE(std::filesystem::exists(dir.Path() / "a.hpak"));
    CHECK_FALSE(std::filesystem::exists(dir.Path() / "a.hpak.tmp"));
    const std::vector<std::string> logged = errors.Take();
    REQUIRE(logged.size() == 1);
    CHECK(logged[0].find("does not match the public key") != std::string::npos);

    CHECK_FALSE(writer.Write(dir.Path() / "b.hpak", FS::PackSecrets{})); // all zero: malformed
    CHECK(errors.Take().size() == 1);
}
