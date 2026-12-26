#include "unity.h"

#include <string.h>

#include "syscfg_codec.h"

/*===头部pack / unpack ===*/
TEST_CASE("codec: header pack -> bytes (little-endian)", "[syscfg_code]") {
    syscfg_header_t h = {0};
    h.magic = SYSCFG_MAGIC;
    h.magic_inv = ~SYSCFG_MAGIC;
    h.header_ver = SYSCFG_HEADER_VER;
    h.schema_ver = SYSCFG_SCHEMA_VER;
    h.payload_len = sizeof(syscfg_payload_v1_t);
    h.seq = 0x11223344u;
    h.flags = 0;
    h.crc32 = 0xAABBCCDDu;

    uint8_t raw[sizeof(syscfg_header_t)];
    syscfg_codec_header_pack(&h, raw);

    TEST_ASSERT_EQUAL_HEX8(0x53, raw[0]); /*"SCFG"小端*/
    TEST_ASSERT_EQUAL_HEX8(0x43, raw[1]);
    TEST_ASSERT_EQUAL_HEX8(0x46, raw[2]);
    TEST_ASSERT_EQUAL_HEX8(0x47, raw[3]);
    TEST_ASSERT_EQUAL_HEX8(0x44, raw[16]); /*seq小端*/
    TEST_ASSERT_EQUAL_HEX8(0x11, raw[19]);

    syscfg_header_t h2;
    syscfg_codec_header_unpack(raw, sizeof(raw), &h2);
    TEST_ASSERT_EQUAL_UINT32(h.magic, h2.magic);
    TEST_ASSERT_EQUAL_UINT32(h.magic_inv, h2.magic_inv);
    TEST_ASSERT_EQUAL_UINT16(h.header_ver, h2.header_ver);
    TEST_ASSERT_EQUAL_UINT16(h.schema_ver, h2.schema_ver);
    TEST_ASSERT_EQUAL_UINT32(h.payload_len, h2.payload_len);
    TEST_ASSERT_EQUAL_UINT32(h.seq, h2.seq);
    TEST_ASSERT_EQUAL_UINT32(h.flags, h2.flags);
    TEST_ASSERT_EQUAL_UINT32(h.crc32, h2.crc32);
}

/*===payload===*/
static void make_valid(syscfg_wifi_t* w, syscfg_system_t* s) {
    memset(w, 0, sizeof(*w));
    memset(s, 0, sizeof(*s));
    w->enabled = true;
    strcpy(w->ssid, "office");
    strcpy(w->password, "p@ss,word");
    strcpy(w->country_code, "CN");
    strcpy(s->hostname, "esp32p4-mdk");
}

TEST_CASE("codec: payload pack/unpack roundtrip", "[syscfg_codec]") {
    syscfg_wifi_t w, w2;
    syscfg_system_t s, s2;
    make_valid(&w, &s);

    uint8_t buf[sizeof(syscfg_payload_v1_t)];
    TEST_ASSERT_TRUE(syscfg_codec_payload_pack(&w, &s, buf, sizeof(buf)));

    TEST_ASSERT_TRUE(syscfg_codec_payload_unpack(buf, sizeof(buf), &w2, &s2));
    TEST_ASSERT_TRUE(w2.enabled);
    TEST_ASSERT_EQUAL_STRING(w.ssid, w2.ssid);
    TEST_ASSERT_EQUAL_STRING(w.password, w2.password);
    TEST_ASSERT_EQUAL_STRING("CN", w2.country_code);
    TEST_ASSERT_EQUAL_STRING(s.hostname, s2.hostname);
}

TEST_CASE("codec: payload pack rejects small buffer", "[syscfg_codec]") {
    syscfg_wifi_t w;
    syscfg_system_t s;
    make_valid(&w, &s);
    uint8_t small[10];
    TEST_ASSERT_FALSE(syscfg_codec_payload_pack(&w, &s, small, sizeof(small)));
}

TEST_CASE("codec: payload pack rejects wrong length", "[syscfg_codec]") {
    uint8_t buf[sizeof(syscfg_payload_v1_t)] = {0};
    syscfg_wifi_t w;
    syscfg_system_t s;
    make_valid(&w, &s);
    TEST_ASSERT_FALSE(syscfg_codec_payload_unpack(buf, sizeof(buf) - 1, &w, &s));
}

/*===CRC===*/
TEST_CASE("codec: crc32 deterministic and input-sensitive", "[syscfg_codec]") {
    const uint8_t a[] = "123456789";
    uint32_t c1 = syscfg_codec_crc32(a, 9);
    TEST_ASSERT_EQUAL_UINT32(c1, syscfg_codec_crc32(a, 9));
    TEST_ASSERT_NOT_EQUAL(c1, syscfg_codec_crc32(a, 8));
}

/* ================= 字段校验 ================= */

TEST_CASE("validate: valid wifi config passes", "[syscfg_codec]") {
    syscfg_wifi_t w;
    syscfg_system_t s;
    make_valid(&w, &s);
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_system(&s));
}

TEST_CASE("validate: enabled with empty ssid is invalid", "[syscfg_codec]") {
    syscfg_wifi_t w;
    syscfg_system_t s;
    make_valid(&w, &s);
    w.ssid[0] = '\0';
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
    w.enabled = false; /* 禁用时空 SSID 可以 */
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
}

TEST_CASE("validate: ssid length 32 ok / 33 fail", "[syscfg_codec]") {
    syscfg_wifi_t w;
    memset(&w, 0, sizeof(w));
    w.enabled = true;
    strcpy(w.country_code, "CN");
    memset(w.ssid, 'a', 32);
    w.ssid[32] = '\0';
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));

    memset(w.ssid, 'a', 33);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
}

TEST_CASE("validate: password length rules", "[syscfg_codec]") {
    syscfg_wifi_t w;
    memset(&w, 0, sizeof(w));
    strcpy(w.ssid, "office");
    strcpy(w.country_code, "CN");

    strcpy(w.password, "");
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_wifi(&w)); /* 开放网络 */

    strcpy(w.password, "1234567"); /* 7 位 → 不行 */
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));

    strcpy(w.password, "12345678"); /* 8 位 OK */
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));

    memset(w.password, 'x', 63);
    w.password[63] = '\0';
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));

    memset(w.password, 'a', 64);
    w.password[64] = '\0'; /* 64 位 hex OK */
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));

    memset(w.password, 'z', 64);
    w.password[64] = '\0'; /* 64 位非 hex → 不行 */
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
}

TEST_CASE("validate: ssid control char rejected", "[syscfg_codec]") {
    syscfg_wifi_t w;
    memset(&w, 0, sizeof(w));
    strcpy(w.ssid, "off");
    strcpy(w.country_code, "CN");
    w.ssid[1] = 0x01;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
}

TEST_CASE("validate: country code must be 2 uppercase alnum", "[syscfg_codec]") {
    syscfg_wifi_t w;
    memset(&w, 0, sizeof(w));
    strcpy(w.ssid, "office");
    strcpy(w.country_code, "cn");
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
    strcpy(w.country_code, "CN");
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
    strcpy(w.country_code, "C");
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_wifi(&w));
}

TEST_CASE("validate: hostname rules", "[syscfg_codec]") {
    syscfg_system_t s;
    memset(&s, 0, sizeof(s));
    strcpy(s.hostname, "esp32p4-mdk");
    TEST_ASSERT_EQUAL(ESP_OK, syscfg_validate_system(&s));

    s.hostname[0] = '\0';
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_system(&s));

    strcpy(s.hostname, "has space");
    TEST_ASSERT_NOT_EQUAL(ESP_OK, syscfg_validate_system(&s));
}
