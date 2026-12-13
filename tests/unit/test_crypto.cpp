#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/bigint.hpp"
#include "crypto/error.hpp"
#include "crypto/random.hpp"
#include "crypto/rc4.hpp"
#include "crypto/sha1.hpp"
#include "crypto/sha256.hpp"

namespace {

std::string ToHex(std::span<const std::byte> bytes) {
    std::string out;
    out.reserve(bytes.size() * 2);
    for (std::byte b : bytes) {
        out += std::format("{:02x}", static_cast<unsigned int>(b));
    }
    return out;
}

std::vector<std::byte> FromHex(std::string_view hex) {
    std::vector<std::byte> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        auto nibble = [](char c) -> unsigned int {
            if (c >= '0' && c <= '9') return static_cast<unsigned int>(c - '0');
            if (c >= 'a' && c <= 'f') return static_cast<unsigned int>(10 + c - 'a');
            return static_cast<unsigned int>(10 + c - 'A');
        };
        out.push_back(static_cast<std::byte>((nibble(hex[i]) << 4U) | nibble(hex[i + 1])));
    }
    return out;
}

} // namespace

TEST(ErrorTest, FormatsDiagnosticContext) {
    auto err = harbour::Error(harbour::ErrorCode::ParseError, "bad token");
    const std::string text = err.ToString();
    EXPECT_NE(text.find("bad token"), std::string::npos);
}

TEST(Sha1Test, MatchesRfc3174Vectors) {
    EXPECT_EQ(ToHex(harbour::Sha1Digest("")), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    EXPECT_EQ(ToHex(harbour::Sha1Digest("abc")), "a9993e364706816aba3e25717850c26c9cd0d89d");
    EXPECT_EQ(
        ToHex(harbour::Sha1Digest("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
        "84983e441c3bd26ebaae4aa1f95129e5e54670f1"
    );

    harbour::Sha1 hasher;
    std::string million_a(1000000, 'a');
    hasher.Update(million_a);
    EXPECT_EQ(ToHex(hasher.Finalize()), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

TEST(Sha256Test, MatchesFips180Vectors) {
    EXPECT_EQ(
        ToHex(harbour::Sha256Digest("")),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
    );
    EXPECT_EQ(
        ToHex(harbour::Sha256Digest("abc")),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
    );
    EXPECT_EQ(
        ToHex(harbour::Sha256Digest("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"
    );

    harbour::Sha256 hasher;
    std::string million_a(1000000, 'a');
    hasher.Update(million_a);
    EXPECT_EQ(
        ToHex(hasher.Finalize()),
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"
    );
}

TEST(CryptoHashTest, MatchesIncrementalAndUnalignedMultiBlockInputs) {
    std::vector<std::byte> data(262144U + 37U);
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<std::byte>((i * 131U + 17U) & 0xFFU);
    }
    const auto unaligned = std::span<const std::byte>(data).subspan(3);

    const auto one_shot_1 = harbour::Sha1Digest(unaligned);
    harbour::Sha1 h1;
    h1.Update(unaligned.subspan(0, 19));
    h1.Update(unaligned.subspan(19, 64000));
    h1.Update(unaligned.subspan(64019));
    EXPECT_EQ(h1.Finalize(), one_shot_1);

    const auto one_shot_256 = harbour::Sha256Digest(unaligned);
    harbour::Sha256 h256;
    h256.Update(unaligned.subspan(0, 17));
    h256.Update(unaligned.subspan(17, 65537));
    h256.Update(unaligned.subspan(65554));
    EXPECT_EQ(h256.Finalize(), one_shot_256);
}

TEST(Rc4Test, MatchesRfc6229KeystreamAndSymmetricDecrypt) {
    const auto key = FromHex("0102030405");
    harbour::Rc4Cipher enc(key);
    std::array<std::byte, 16> buffer{};
    enc.ApplyInPlace(buffer);
    EXPECT_EQ(ToHex(buffer), "b2396305f03dc027ccc3524a0a1118a8");

    harbour::Rc4Cipher enc2(key);
    enc2.Discard(1024);
    std::vector<std::byte> payload = FromHex("deadbeefcafebabe");
    const auto original = payload;
    enc2.ApplyInPlace(payload);
    EXPECT_NE(payload, original);

    harbour::Rc4Cipher dec2(key);
    dec2.Discard(1024);
    dec2.ApplyInPlace(payload);
    EXPECT_EQ(payload, original);
}

TEST(BigIntTest, ComputesSmallModPowAnd768BitMseDiffieHellman) {
    using harbour::BigUint;
    const auto base = BigUint::FromUint64(4);
    const auto exp = BigUint::FromUint64(13);
    const auto mod = BigUint::FromUint64(497);
    const auto res = BigUint::ModPow(base, exp, mod);
    EXPECT_EQ(res, BigUint::FromUint64(445));

    // Official MSE/PE 768-bit prime P
    const auto p_bytes = FromHex(
        "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74"
        "020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F1437"
        "4FE1356D6D51C245E485B576625E7EC6F44C42E9A63A3620FFFFFFFFFFFFFFFF"
    );
    const auto p = BigUint::FromBigEndianBytes(p_bytes);
    const auto g = BigUint::FromUint64(2);
    const auto a = BigUint::FromBigEndianBytes(FromHex("0123456789abcdef0123456789abcdef01234567"));
    const auto b = BigUint::FromBigEndianBytes(FromHex("fedcba9876543210fedcba9876543210fedcba98"));

    const auto ya = BigUint::ModPow(g, a, p);
    EXPECT_EQ(
        ya.ToBigEndianBytes(96),
        FromHex(
            "0ac686f018c221e32d3267dabc909c7571d6daac3a982ff99474cd5f0a22dc56"
            "db7b038471dd21fda504be65097fc946114b8101a427a5235102bf2252bb3678"
            "67770711d3ac421c9a8fbd8f282f35e4b849828f205338607d6b5229fbd887e5"
        )
    );
    const auto yb = BigUint::ModPow(g, b, p);
    const auto s1 = BigUint::ModPow(yb, a, p).ToBigEndianBytes(96);
    const auto s2 = BigUint::ModPow(ya, b, p).ToBigEndianBytes(96);
    EXPECT_EQ(s1.size(), 96U);
    EXPECT_EQ(s1, s2);
}

TEST(RandomTest, FillsNonZeroEntropyBytes) {
    std::array<std::byte, 32> buf1{};
    std::array<std::byte, 32> buf2{};
    ASSERT_TRUE(harbour::FillRandomBytes(buf1).has_value());
    ASSERT_TRUE(harbour::FillRandomBytes(buf2).has_value());
    EXPECT_NE(buf1, buf2);
}
