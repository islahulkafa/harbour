#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum HarbourFfiStatus {
    HARBOUR_FFI_OK = 0,
    HARBOUR_FFI_INVALID_ARGUMENT = 1,
    HARBOUR_FFI_PARSE_ERROR = 2,
    HARBOUR_FFI_OUT_OF_RANGE = 3,
    HARBOUR_FFI_PROTOCOL_ERROR = 4,
    HARBOUR_FFI_HASH_MISMATCH = 5,
    HARBOUR_FFI_INTERNAL_FAULT = 6,
    HARBOUR_FFI_NETWORK_ERROR = 7,
    HARBOUR_FFI_NOT_FOUND = 8,
    HARBOUR_FFI_PERMISSION_DENIED = 9,
} HarbourFfiStatus;

typedef struct HarbourFfiBytes {
    uint8_t* data;
    size_t len;
    size_t cap;
} HarbourFfiBytes;

void harbour_rs_free_bytes(HarbourFfiBytes buf);

HarbourFfiStatus harbour_rs_inflate_raw(
    const uint8_t* input, size_t input_len, size_t max_output_bytes,
    HarbourFfiBytes* out_bytes, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_inflate_zlib(
    const uint8_t* input, size_t input_len, size_t max_output_bytes,
    HarbourFfiBytes* out_bytes, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_inflate_gzip(
    const uint8_t* input, size_t input_len, size_t max_output_bytes,
    HarbourFfiBytes* out_bytes, HarbourFfiBytes* out_error);

typedef enum HarbourBencodeTag {
    HARBOUR_BENCODE_INT = 0,
    HARBOUR_BENCODE_BYTES = 1,
    HARBOUR_BENCODE_LIST = 2,
    HARBOUR_BENCODE_DICT = 3, /* len = number of key-value pairs; children alternate key(BYTES), val */
} HarbourBencodeTag;

typedef struct HarbourBencodeNode {
    uint8_t tag;
    int64_t int_val;
    size_t offset; /* byte slice offset into input (decode) or byte slab (encode) */
    size_t len;    /* byte slice length (BYTES) or element/pair count (LIST/DICT) */
} HarbourBencodeNode;

typedef struct HarbourBencodeDecodeResult {
    HarbourBencodeNode* nodes;
    size_t nodes_len;
    size_t nodes_cap;
    size_t consumed;
    bool has_raw_info;
    size_t raw_info_offset;
    size_t raw_info_len;
} HarbourBencodeDecodeResult;

void harbour_rs_free_bencode_result(HarbourBencodeDecodeResult res);

HarbourFfiStatus harbour_rs_bencode_decode(
    const uint8_t* input, size_t input_len, size_t max_depth,
    bool allow_trailing, bool track_top_info,
    HarbourBencodeDecodeResult* out_result, HarbourFfiBytes* out_error);

HarbourFfiStatus harbour_rs_bencode_encode(
    const HarbourBencodeNode* nodes, size_t nodes_len,
    const uint8_t* byte_slab, size_t byte_slab_len,
    HarbourFfiBytes* out_bytes, HarbourFfiBytes* out_error);

typedef struct HarbourSha1State {
    uint32_t state[5];
    uint8_t buffer[64];
    uint64_t total_bits;
    size_t buffer_used;
} HarbourSha1State;

typedef struct HarbourSha256State {
    uint32_t state[8];
    uint8_t buffer[64];
    uint64_t total_bits;
    size_t buffer_used;
} HarbourSha256State;

void harbour_rs_sha1_init(HarbourSha1State* st);
void harbour_rs_sha1_update(HarbourSha1State* st, const uint8_t* data, size_t len);
void harbour_rs_sha1_finalize(HarbourSha1State* st, uint8_t out_digest[20]);
void harbour_rs_sha1_digest(const uint8_t* data, size_t len, uint8_t out_digest[20]);

void harbour_rs_sha256_init(HarbourSha256State* st);
void harbour_rs_sha256_update(HarbourSha256State* st, const uint8_t* data, size_t len);
void harbour_rs_sha256_finalize(HarbourSha256State* st, uint8_t out_digest[32]);
void harbour_rs_sha256_digest(const uint8_t* data, size_t len, uint8_t out_digest[32]);

void harbour_rs_merkle_zero_hash(uint32_t height, uint8_t out_hash[32]);
void harbour_rs_merkle_hash_pair(const uint8_t left[32], const uint8_t right[32], uint8_t out_hash[32]);
HarbourFfiStatus harbour_rs_merkle_compute_block_hashes(
    const uint8_t* piece_data, size_t piece_len,
    HarbourFfiBytes* out_hashes_32n);
void harbour_rs_merkle_compute_piece_root(
    const uint8_t* piece_data, size_t piece_len, uint32_t piece_length,
    bool pad_to_piece_length, uint8_t out_root[32]);
void harbour_rs_merkle_compute_piece_root_from_blocks(
    const uint8_t* block_hashes, size_t block_count, uint32_t piece_length,
    bool pad_to_piece_length, uint8_t out_root[32]);
void harbour_rs_merkle_compute_file_root(
    const uint8_t* piece_hashes, size_t piece_count, uint32_t piece_length,
    uint8_t out_root[32]);
HarbourFfiStatus harbour_rs_merkle_build_uncle_proof(
    const uint8_t* base_nodes, size_t base_count, uint32_t base_height,
    uint32_t index, uint32_t length, uint32_t proof_layers,
    HarbourFfiBytes* out_uncles_32n);
bool harbour_rs_merkle_verify_proof(
    const uint8_t expected_root[32], uint32_t base_height, uint32_t index,
    const uint8_t* hashes, size_t hash_count,
    const uint8_t* uncles, size_t uncle_count);

typedef struct HarbourRc4State {
    uint8_t sbox[256];
    uint8_t i;
    uint8_t j;
} HarbourRc4State;

void harbour_rs_rc4_init(HarbourRc4State* st, const uint8_t* key, size_t key_len);
void harbour_rs_rc4_discard(HarbourRc4State* st, size_t count);
void harbour_rs_rc4_apply(HarbourRc4State* st, uint8_t* data, size_t len);

typedef struct HarbourFfiLimbs {
    uint32_t* data;
    size_t len;
    size_t cap;
} HarbourFfiLimbs;

void harbour_rs_free_limbs(HarbourFfiLimbs limbs);

HarbourFfiStatus harbour_rs_bigint_multiply(
    const uint32_t* lhs, size_t lhs_len,
    const uint32_t* rhs, size_t rhs_len,
    HarbourFfiLimbs* out);
HarbourFfiStatus harbour_rs_bigint_modulo(
    const uint32_t* dividend, size_t dividend_len,
    const uint32_t* divisor, size_t divisor_len,
    HarbourFfiLimbs* out);
HarbourFfiStatus harbour_rs_bigint_modpow(
    const uint32_t* base, size_t base_len,
    const uint32_t* exp, size_t exp_len,
    const uint32_t* modulus, size_t modulus_len,
    HarbourFfiLimbs* out);

typedef struct HarbourFfiBytesList {
    HarbourFfiBytes* items;
    size_t len;
    size_t cap;
} HarbourFfiBytesList;

typedef struct HarbourFfiByteView {
    const uint8_t* data;
    size_t len;
} HarbourFfiByteView;

void harbour_rs_free_bytes_list(HarbourFfiBytesList list);

typedef struct HarbourIpAddr {
    bool is_v6;
    uint8_t bytes[16];
} HarbourIpAddr;

typedef struct HarbourEndpoint {
    HarbourIpAddr ip;
    uint16_t port;
} HarbourEndpoint;

typedef struct HarbourEndpointList {
    HarbourEndpoint* items;
    size_t len;
    size_t cap;
} HarbourEndpointList;

void harbour_rs_free_endpoint_list(HarbourEndpointList list);

typedef struct HarbourKeyValue {
    HarbourFfiBytes key;
    HarbourFfiBytes value;
} HarbourKeyValue;

void harbour_rs_free_key_value(HarbourKeyValue pair);

typedef struct HarbourDhtNodeInfo {
    uint8_t id[20];
    HarbourEndpoint ep;
} HarbourDhtNodeInfo;

typedef struct HarbourSocks5Packet {
    HarbourEndpoint endpoint;
    size_t domain_offset; /* Nonzero for a domain in the caller's original bytes. */
    size_t domain_len;
    size_t consumed;
} HarbourSocks5Packet;

HarbourFfiStatus harbour_rs_socks5_greeting_encode(bool user_pass, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_socks5_method_parse(HarbourFfiByteView data, uint8_t* method,
    size_t* consumed, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_socks5_auth_encode(HarbourFfiByteView user, HarbourFfiByteView pass,
    HarbourFfiBytes* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_socks5_auth_parse(HarbourFfiByteView data,
    size_t* consumed, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_socks5_connect_encode(HarbourFfiByteView host, uint16_t port,
    const HarbourIpAddr* ip, HarbourFfiBytes* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_socks5_connect_parse(HarbourFfiByteView data,
    size_t* consumed, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_socks5_udp_associate_encode(HarbourFfiByteView host, uint16_t port,
    const HarbourIpAddr* ip, HarbourFfiBytes* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_socks5_udp_associate_parse(HarbourFfiByteView data,
    HarbourSocks5Packet* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_socks5_udp_datagram_encode(const HarbourEndpoint* target,
    HarbourFfiByteView data, HarbourFfiBytes* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_socks5_udp_datagram_parse(HarbourFfiByteView data,
    HarbourSocks5Packet* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_proxy_base64_encode(HarbourFfiByteView data, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_http_connect_encode(HarbourFfiByteView host, uint16_t port,
    HarbourFfiByteView user, HarbourFfiByteView pass, HarbourFfiBytes* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_http_connect_parse(HarbourFfiByteView data,
    size_t* consumed, HarbourFfiBytes* error);

typedef struct HarbourNatPmpMapping {
    uint16_t internal_port;
    uint16_t external_port;
    uint32_t lifetime_sec;
} HarbourNatPmpMapping;

HarbourFfiStatus harbour_rs_lsd_encode(uint16_t port, const uint8_t (*hashes)[20], size_t hashes_len,
    HarbourFfiByteView cookie, bool ipv6, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_lsd_parse(HarbourFfiByteView data, HarbourFfiByteView cookie,
    uint16_t* port, HarbourFfiBytes* hashes);
HarbourFfiStatus harbour_rs_natpmp_encode(uint16_t internal_port, uint16_t external_port,
    uint32_t lifetime_sec, bool tcp, uint8_t out[12]);
HarbourFfiStatus harbour_rs_natpmp_parse(HarbourFfiByteView data,
    HarbourNatPmpMapping* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_upnp_ssdp_location(HarbourFfiByteView data, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_upnp_control_url(HarbourFfiByteView xml, HarbourFfiByteView desc_url,
    HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_upnp_wanip_v1_control_url(HarbourFfiByteView xml,
    HarbourFfiByteView desc_url, HarbourFfiBytes* out);

typedef struct HarbourPeerHandshake {
    uint8_t reserved[8];
    uint8_t info_hash[20];
    uint8_t peer_id[20];
} HarbourPeerHandshake;

typedef enum HarbourWireMessageTag {
    HARBOUR_WIRE_KEEP_ALIVE = 0,
    HARBOUR_WIRE_CHOKE = 1,
    HARBOUR_WIRE_UNCHOKE = 2,
    HARBOUR_WIRE_INTERESTED = 3,
    HARBOUR_WIRE_NOT_INTERESTED = 4,
    HARBOUR_WIRE_HAVE = 5,
    HARBOUR_WIRE_BITFIELD = 6,
    HARBOUR_WIRE_REQUEST = 7,
    HARBOUR_WIRE_PIECE = 8,
    HARBOUR_WIRE_CANCEL = 9,
    HARBOUR_WIRE_PORT = 10,
    HARBOUR_WIRE_SUGGEST_PIECE = 11,
    HARBOUR_WIRE_HAVE_ALL = 12,
    HARBOUR_WIRE_HAVE_NONE = 13,
    HARBOUR_WIRE_REJECT_REQUEST = 14,
    HARBOUR_WIRE_ALLOWED_FAST = 15,
    HARBOUR_WIRE_EXTENDED = 16,
    HARBOUR_WIRE_HASH_REQUEST = 17,
    HARBOUR_WIRE_HASHES = 18,
    HARBOUR_WIRE_HASH_REJECT = 19,
} HarbourWireMessageTag;

typedef struct HarbourWireMessage {
    uint8_t tag;
    uint8_t ext_id;
    uint16_t listen_port;
    uint32_t piece_index;
    uint32_t index;
    uint32_t begin;
    uint32_t length;
    uint32_t base_layer;
    uint32_t proof_layers;
    uint8_t pieces_root[32];
    HarbourFfiBytes payload; /* bitfield, block, extended payload, or 32*N hashes */
} HarbourWireMessage;

void harbour_rs_free_wire_message(HarbourWireMessage msg);
void harbour_rs_peer_encode_handshake(const HarbourPeerHandshake* hs, uint8_t out[68]);
HarbourFfiStatus harbour_rs_peer_try_decode_handshake(
    const uint8_t* buffer, size_t buffer_len,
    bool* out_complete, HarbourPeerHandshake* out_hs, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_peer_encode_message(
    const HarbourWireMessage* msg, const uint8_t* payload_data, size_t payload_len,
    HarbourFfiBytes* out_bytes, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_peer_try_decode_message(
    const uint8_t* buffer, size_t buffer_len,
    size_t* out_consumed, bool* out_has_msg,
    HarbourWireMessage* out_msg, HarbourFfiBytes* out_error);
bool harbour_rs_peer_validate_bitfield(
    const uint8_t* bitfield, size_t bitfield_len, uint32_t piece_count);
HarbourFfiStatus harbour_rs_peer_allowed_fast_set(
    const HarbourIpAddr* peer_ip, const uint8_t info_hash[20],
    uint32_t piece_count, uint32_t max_count, HarbourFfiLimbs* out);

typedef struct HarbourUtpHeader {
    uint8_t type;
    uint8_t version;
    uint8_t extension;
    uint16_t connection_id;
    uint32_t timestamp_us;
    uint32_t timestamp_diff_us;
    uint32_t wnd_size;
    uint16_t seq_nr;
    uint16_t ack_nr;
} HarbourUtpHeader;

typedef struct HarbourUtpDecodedPacket {
    HarbourUtpHeader header;
    HarbourFfiBytes sack_bitmask;
    size_t payload_offset;
    size_t payload_len;
} HarbourUtpDecodedPacket;

bool harbour_rs_utp_is_likely(const uint8_t* data, size_t len);
HarbourFfiStatus harbour_rs_utp_encode(
    const HarbourUtpHeader* header,
    const uint8_t* sack, size_t sack_len,
    const uint8_t* payload, size_t payload_len,
    HarbourFfiBytes* out_bytes, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_utp_decode(
    const uint8_t* data, size_t len,
    HarbourUtpDecodedPacket* out_packet, HarbourFfiBytes* out_error);

typedef enum HarbourKrpcType {
    HARBOUR_KRPC_QUERY = 0,
    HARBOUR_KRPC_RESPONSE = 1,
    HARBOUR_KRPC_ERROR = 2,
} HarbourKrpcType;

typedef struct HarbourKrpcMessage {
    uint8_t type;
    HarbourFfiBytes transaction_id;
    HarbourFfiBytes method;
    uint8_t sender_id[20];
    uint8_t target_or_info_hash[20];
    uint16_t announce_port;
    bool implied_port;
    HarbourFfiBytes token;
    HarbourEndpoint* peers;
    size_t peers_len;
    size_t peers_cap;
    HarbourDhtNodeInfo* nodes;
    size_t nodes_len;
    size_t nodes_cap;
    bool has_want;
    bool want_v4;
    bool want_v6;
    bool scrape;
    bool seed;
    bool read_only;
    bool has_external_ip;
    HarbourIpAddr external_ip;
    bool has_bf_seeders;
    uint8_t bf_seeders[256];
    bool has_bf_peers;
    uint8_t bf_peers[256];
    int64_t error_code;
    HarbourFfiBytes error_message;
} HarbourKrpcMessage;

void harbour_rs_free_krpc_message(HarbourKrpcMessage msg);
HarbourFfiStatus harbour_rs_krpc_parse(
    const uint8_t* data, size_t len,
    HarbourKrpcMessage* out_msg, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_krpc_build_ping_query(
    const uint8_t* tx_id, size_t tx_id_len, const uint8_t self_id[20],
    bool read_only, HarbourFfiBytes* out_bytes);
HarbourFfiStatus harbour_rs_krpc_build_find_node_query(
    const uint8_t* tx_id, size_t tx_id_len, const uint8_t self_id[20],
    const uint8_t target[20], bool want_v4, bool want_v6, bool read_only,
    HarbourFfiBytes* out_bytes);
HarbourFfiStatus harbour_rs_krpc_build_get_peers_query(
    const uint8_t* tx_id, size_t tx_id_len, const uint8_t self_id[20],
    const uint8_t info_hash[20], bool want_v4, bool want_v6, bool scrape, bool read_only,
    HarbourFfiBytes* out_bytes);
HarbourFfiStatus harbour_rs_krpc_build_announce_peer_query(
    const uint8_t* tx_id, size_t tx_id_len, const uint8_t self_id[20],
    const uint8_t info_hash[20], uint16_t port,
    const uint8_t* token, size_t token_len,
    bool implied_port, bool want_v4, bool want_v6, bool seed, bool read_only,
    HarbourFfiBytes* out_bytes);
HarbourFfiStatus harbour_rs_krpc_build_ping_response(
    const uint8_t* tx_id, size_t tx_id_len, const uint8_t self_id[20],
    const HarbourEndpoint* external_ep, HarbourFfiBytes* out_bytes);
HarbourFfiStatus harbour_rs_krpc_build_find_node_response(
    const uint8_t* tx_id, size_t tx_id_len, const uint8_t self_id[20],
    const HarbourDhtNodeInfo* nodes, size_t nodes_len,
    bool include_v4, bool include_v6, const HarbourEndpoint* external_ep,
    HarbourFfiBytes* out_bytes);
HarbourFfiStatus harbour_rs_krpc_build_get_peers_response(
    const uint8_t* tx_id, size_t tx_id_len, const uint8_t self_id[20],
    const uint8_t* token, size_t token_len,
    const HarbourEndpoint* peers, size_t peers_len,
    const HarbourDhtNodeInfo* nodes, size_t nodes_len,
    bool include_v4, bool include_v6, const HarbourEndpoint* external_ep,
    const uint8_t* bf_seeders_256, const uint8_t* bf_peers_256,
    HarbourFfiBytes* out_bytes);
HarbourFfiStatus harbour_rs_krpc_build_error_response(
    const uint8_t* tx_id, size_t tx_id_len, int64_t code,
    const uint8_t* msg, size_t msg_len, HarbourFfiBytes* out_bytes);

typedef struct HarbourParsedUrl {
    HarbourFfiBytes scheme;
    HarbourFfiBytes host;
    uint16_t port;
    HarbourFfiBytes path_and_query;
} HarbourParsedUrl;

void harbour_rs_free_parsed_url(HarbourParsedUrl url);
HarbourFfiStatus harbour_rs_url_parse(
    const uint8_t* url, size_t url_len,
    HarbourParsedUrl* out_url, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_url_resolve(
    const uint8_t* base, size_t base_len,
    const uint8_t* reference, size_t reference_len,
    HarbourFfiBytes* out_bytes);
HarbourFfiStatus harbour_rs_url_percent_encode(
    const uint8_t* data, size_t len, HarbourFfiBytes* out_bytes);

typedef struct HarbourMagnetRange {
    size_t first;
    size_t last;
} HarbourMagnetRange;

typedef struct HarbourMagnetUri {
    uint8_t info_hash[20];
    bool has_v1;
    uint8_t info_hash_v1[20];
    bool has_v2;
    uint8_t info_hash_v2[32];
    HarbourFfiBytes display_name;
    HarbourFfiBytesList trackers;
    HarbourFfiBytesList peer_hints;
    HarbourFfiBytesList web_seeds;
    HarbourMagnetRange* select_only;
    size_t select_only_len;
    size_t select_only_cap;
} HarbourMagnetUri;

void harbour_rs_free_magnet_uri(HarbourMagnetUri uri);
HarbourFfiStatus harbour_rs_magnet_parse(
    const uint8_t* uri, size_t uri_len,
    HarbourMagnetUri* out_uri, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_magnet_format(
    const uint8_t* v1_hash_20, const uint8_t* v2_hash_32,
    const uint8_t* display_name, size_t display_name_len,
    const HarbourFfiByteView* trackers, size_t trackers_len,
    const HarbourMagnetRange* select_only, size_t select_only_len,
    HarbourFfiBytes* out_bytes);

typedef struct HarbourIpRangeV4 {
    uint32_t start;
    uint32_t end;
} HarbourIpRangeV4;

typedef struct HarbourIpRangeV6 {
    uint8_t start[16];
    uint8_t end[16];
} HarbourIpRangeV6;

typedef struct HarbourIpFilterData {
    HarbourIpRangeV4* v4;
    size_t v4_len;
    size_t v4_cap;
    HarbourIpRangeV6* v6;
    size_t v6_len;
    size_t v6_cap;
} HarbourIpFilterData;

void harbour_rs_free_ip_filter(HarbourIpFilterData data);
HarbourFfiStatus harbour_rs_ip_filter_parse(
    const uint8_t* content, size_t content_len,
    HarbourIpFilterData* out_data, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_ip_filter_finalize(
    const HarbourIpRangeV4* v4, size_t v4_len,
    const HarbourIpRangeV6* v6, size_t v6_len,
    HarbourIpFilterData* out_data);

typedef struct HarbourRssArticle {
    HarbourFfiBytes guid;
    HarbourFfiBytes title;
    HarbourFfiBytes torrent_url;
    HarbourFfiBytes published;
    uint64_t size_bytes;
} HarbourRssArticle;

typedef struct HarbourRssParsedFeed {
    HarbourFfiBytes title;
    HarbourRssArticle* articles;
    size_t articles_len;
    size_t articles_cap;
} HarbourRssParsedFeed;

void harbour_rs_free_rss_feed(HarbourRssParsedFeed feed);
HarbourFfiStatus harbour_rs_rss_parse_xml(
    const uint8_t* xml, size_t xml_len,
    HarbourRssParsedFeed* out_feed, HarbourFfiBytes* out_error);

typedef struct HarbourTorznabCategory {
    uint32_t id;
    HarbourFfiBytes name;
} HarbourTorznabCategory;

typedef struct HarbourTorznabCaps {
    HarbourTorznabCategory* categories;
    size_t len;
    size_t cap;
} HarbourTorznabCaps;

typedef struct HarbourTorznabResult {
    HarbourFfiBytes title;
    HarbourFfiBytes indexer_name;
    HarbourFfiBytes indexer_id;
    HarbourFfiBytes download_url;
    HarbourFfiBytes magnet_url;
    HarbourFfiBytes info_hash;
    HarbourFfiBytes category;
    HarbourFfiBytes published;
    uint64_t size_bytes;
    uint32_t seeders;
    uint32_t peers;
    double download_volume_factor;
} HarbourTorznabResult;

typedef struct HarbourTorznabFeed {
    HarbourTorznabResult* rows;
    size_t len;
    size_t cap;
} HarbourTorznabFeed;

void harbour_rs_free_torznab_feed(HarbourTorznabFeed feed);
void harbour_rs_free_torznab_caps(HarbourTorznabCaps caps);
HarbourFfiStatus harbour_rs_torznab_parse_feed(
    const uint8_t* xml, size_t xml_len,
    const uint8_t* indexer_id, size_t indexer_id_len,
    const uint8_t* indexer_name, size_t indexer_name_len,
    HarbourTorznabFeed* out_feed, HarbourFfiBytes* out_error);
HarbourFfiStatus harbour_rs_torznab_parse_caps(
    const uint8_t* xml, size_t xml_len,
    HarbourTorznabCaps* out_caps, HarbourFfiBytes* out_error);

typedef struct HarbourHttpResponse {
    int32_t status_code;
    HarbourKeyValue* headers;
    size_t headers_len;
    size_t headers_cap;
    HarbourFfiBytes body;
} HarbourHttpResponse;

HarbourFfiStatus harbour_rs_http_response_parse(HarbourFfiByteView data, size_t max_body_bytes,
    HarbourHttpResponse* out, HarbourFfiBytes* error);
void harbour_rs_free_http_response(HarbourHttpResponse response);
bool harbour_rs_retry_after_seconds(HarbourFfiByteView data, uint32_t* out);

typedef struct HarbourTrackerAnnounce {
    uint8_t info_hash[20];
    uint8_t peer_id[20];
    uint16_t port;
    uint64_t uploaded;
    uint64_t downloaded;
    uint64_t left;
    uint8_t event;
    uint32_t numwant;
    HarbourFfiByteView ipv6_hint;
    HarbourFfiByteView ipv4_hint;
} HarbourTrackerAnnounce;

typedef struct HarbourTrackerResponse {
    uint32_t interval_sec;
    uint32_t min_interval_sec;
    uint32_t seeders;
    uint32_t leechers;
    HarbourEndpointList peers;
} HarbourTrackerResponse;

typedef struct HarbourScrapeStats {
    uint32_t seeders;
    uint32_t leechers;
    uint32_t completed;
} HarbourScrapeStats;

typedef struct HarbourScrapeList {
    HarbourScrapeStats* items;
    size_t len;
    size_t cap;
} HarbourScrapeList;

HarbourFfiStatus harbour_rs_http_announce_url(HarbourFfiByteView base,
    const HarbourTrackerAnnounce* req, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_http_scrape_url(HarbourFfiByteView base,
    const uint8_t hash[20], HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_http_tracker_parse(HarbourFfiByteView data,
    HarbourTrackerResponse* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_http_scrape_parse(HarbourFfiByteView data,
    const uint8_t hash[20], HarbourScrapeStats* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_udp_tracker_connect_request(uint32_t transaction, uint8_t out[16]);
HarbourFfiStatus harbour_rs_udp_tracker_announce_request(uint64_t id, uint32_t transaction,
    const HarbourTrackerAnnounce* req, uint8_t out[98]);
HarbourFfiStatus harbour_rs_udp_tracker_scrape_request(uint64_t id, uint32_t transaction,
    const uint8_t (*hashes)[20], size_t count, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_udp_tracker_connect_parse(HarbourFfiByteView data,
    uint32_t transaction, uint64_t* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_udp_tracker_announce_parse(HarbourFfiByteView data,
    uint32_t transaction, bool ipv6, HarbourTrackerResponse* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_udp_tracker_scrape_parse(HarbourFfiByteView data,
    uint32_t transaction, size_t count, HarbourScrapeList* out, HarbourFfiBytes* error);
void harbour_rs_free_scrape_list(HarbourScrapeList list);

typedef struct HarbourPieceLayer {
    uint8_t root[32];
    HarbourFfiBytes hashes;
} HarbourPieceLayer;

typedef struct HarbourTorrentFileEntry {
    HarbourFfiBytesList path_parts;
    uint64_t length;
    uint64_t offset;
    bool is_pad;
    bool has_pieces_root;
    uint8_t pieces_root[32];
    uint32_t first_piece;
} HarbourTorrentFileEntry;

typedef struct HarbourTorrentMeta {
    uint8_t version;
    bool has_v1;
    bool has_v2;
    uint8_t info_hash_v1[20];
    uint8_t info_hash_v2[32];
    HarbourFfiBytes name;
    uint32_t piece_length;
    uint32_t total_pieces;
    HarbourFfiBytes piece_hashes;
    HarbourPieceLayer* piece_layers;
    size_t piece_layers_len;
    size_t piece_layers_cap;
    uint64_t total_length;
    HarbourTorrentFileEntry* files;
    size_t files_len;
    size_t files_cap;
    HarbourFfiBytesList* tracker_tiers;
    size_t tracker_tiers_len;
    size_t tracker_tiers_cap;
    HarbourFfiBytesList web_seeds;
    bool is_private;
    HarbourFfiBytes raw_info;
} HarbourTorrentMeta;

typedef struct HarbourByteViewList {
    const HarbourFfiByteView* items;
    size_t len;
} HarbourByteViewList;

typedef struct HarbourPieceLayerView {
    uint8_t root[32];
    HarbourFfiByteView hashes;
} HarbourPieceLayerView;

typedef struct HarbourTorrentExportInput {
    HarbourFfiByteView raw_info;
    const HarbourByteViewList* tracker_tiers;
    size_t tracker_tiers_len;
    const HarbourPieceLayerView* piece_layers;
    size_t piece_layers_len;
    HarbourByteViewList web_seeds;
} HarbourTorrentExportInput;

/* Optional native path key, invoked synchronously for v1/Hybrid path comparisons.
 * Parts are borrowed only during the call. On success, `key` borrows caller-owned
 * scratch valid until the next callback or the parse function returns. */
typedef HarbourFfiStatus (*HarbourTorrentPathKey)(void* context, HarbourByteViewList parts,
    HarbourFfiByteView* key);
HarbourFfiStatus harbour_rs_torrent_parse_bytes(HarbourFfiByteView input,
    HarbourTorrentPathKey path_key, void* context, HarbourTorrentMeta* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_torrent_parse_info(HarbourFfiByteView input,
    HarbourTorrentPathKey path_key, void* context, HarbourTorrentMeta* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_torrent_export_bytes(const HarbourTorrentExportInput* input,
    HarbourFfiByteView created_by, HarbourFfiBytes* out, HarbourFfiBytes* error);
void harbour_rs_free_torrent_meta(HarbourTorrentMeta meta);

typedef struct HarbourFileRename {
    size_t index;
    HarbourFfiBytes path;
} HarbourFileRename;

typedef struct HarbourResumeData {
    uint8_t info_hash[20];
    bool has_info_hash_v2;
    uint8_t info_hash_v2[32];
    HarbourFfiBytes name;
    HarbourFfiBytes save_path;
    size_t piece_count;
    HarbourFfiBytes pieces;
    HarbourFfiBytes file_priorities;
    uint64_t uploaded_bytes;
    uint64_t downloaded_bytes;
    bool paused;
    bool sequential;
    HarbourFfiBytesList trackers;
    int64_t added_unix_time;
    int64_t completed_unix_time;
    int64_t saved_unix_time;
    HarbourFfiBytes category;
    HarbourFfiBytesList tags;
    uint32_t queue_position;
    uint64_t seeding_seconds;
    uint64_t download_limit_bps;
    uint64_t upload_limit_bps;
    HarbourFfiBytesList web_seeds;
    double seed_ratio_override;
    int32_t seed_time_override_minutes;
    uint8_t completion_mode_override;
    bool completion_pending;
    HarbourFfiBytes final_save_path;
    bool uses_incomplete_ext;
    bool first_last_piece_priority;
    bool super_seeding;
    bool auto_tmm;
    HarbourFileRename* file_renames;
    size_t file_renames_len;
    size_t file_renames_cap;
    HarbourPieceLayer* piece_layers;
    size_t piece_layers_len;
    size_t piece_layers_cap;
} HarbourResumeData;

/* Encode borrows input; only a successful decode result is owned by Rust. */
HarbourFfiStatus harbour_rs_resume_encode(const HarbourResumeData* input,
    HarbourFfiBytes* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_resume_decode(HarbourFfiByteView input,
    HarbourResumeData* out, HarbourFfiBytes* error);
void harbour_rs_free_resume_data(HarbourResumeData resume);

typedef struct HarbourExtendedHandshake {
    uint8_t ut_metadata_id;
    uint8_t ut_pex_id;
    uint8_t ut_holepunch_id;
    uint32_t metadata_size;
    uint16_t listen_port;
    HarbourFfiBytes client_version;
    HarbourIpAddr your_ip;
    bool has_your_ip;
    uint32_t reqq;
    bool upload_only;
} HarbourExtendedHandshake;

typedef struct HarbourMetadataMessage {
    uint8_t kind;
    uint32_t piece;
    uint32_t total_size;
    size_t payload_offset;
} HarbourMetadataMessage;

typedef struct HarbourPexMessage {
    HarbourEndpointList added;
    HarbourEndpointList dropped;
} HarbourPexMessage;

typedef struct HarbourHolepunchMessage {
    uint8_t kind;
    HarbourEndpoint endpoint;
    uint32_t error;
} HarbourHolepunchMessage;

HarbourFfiStatus harbour_rs_ext_handshake_encode(const HarbourExtendedHandshake* input,
    HarbourFfiByteView client, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_ext_handshake_parse(HarbourFfiByteView input,
    HarbourExtendedHandshake* out, HarbourFfiBytes* error);
void harbour_rs_free_extended_handshake(HarbourExtendedHandshake value);
HarbourFfiStatus harbour_rs_ext_metadata_encode(uint8_t kind, uint32_t piece, uint32_t total_size,
    HarbourFfiByteView input, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_ext_metadata_parse(HarbourFfiByteView input,
    HarbourMetadataMessage* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_ext_pex_encode(const HarbourEndpoint* added, size_t added_len,
    const HarbourEndpoint* dropped, size_t dropped_len, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_ext_pex_parse(HarbourFfiByteView input,
    HarbourPexMessage* out, HarbourFfiBytes* error);
void harbour_rs_free_pex_message(HarbourPexMessage value);
HarbourFfiStatus harbour_rs_ext_holepunch_encode(const HarbourHolepunchMessage* input,
    HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_ext_holepunch_parse(HarbourFfiByteView input,
    HarbourHolepunchMessage* out, HarbourFfiBytes* error);

typedef struct HarbourSemVer {
    uint32_t major, minor, patch;
    HarbourFfiBytes prerelease;
} HarbourSemVer;

typedef struct HarbourGitHubReleaseInfo {
    HarbourFfiBytes tag_name, version, name, html_url, body, installer_url, portable_url;
    bool draft, prerelease;
} HarbourGitHubReleaseInfo;

typedef struct HarbourMarkdownSpan {
    HarbourFfiBytes text;
    uint8_t style;
} HarbourMarkdownSpan;

typedef struct HarbourMarkdownBlock {
    uint8_t kind;
    HarbourMarkdownSpan* spans;
    size_t len, cap;
} HarbourMarkdownBlock;

typedef struct HarbourMarkdownBlockList {
    HarbourMarkdownBlock* items;
    size_t len, cap;
} HarbourMarkdownBlockList;

HarbourFfiStatus harbour_rs_semver_parse(HarbourFfiByteView text, bool* out_found,
    HarbourSemVer* out);
int32_t harbour_rs_semver_compare(const HarbourSemVer* a, const HarbourSemVer* b);
bool harbour_rs_semver_is_update_available(HarbourFfiByteView current,
    HarbourFfiByteView latest_tag);
HarbourFfiStatus harbour_rs_github_release_parse(HarbourFfiByteView json,
    HarbourFfiByteView default_url, HarbourGitHubReleaseInfo* out, HarbourFfiBytes* error);
HarbourFfiStatus harbour_rs_release_notes_parse(HarbourFfiByteView markdown,
    HarbourMarkdownBlockList* out);
void harbour_rs_free_semver(HarbourSemVer result);
void harbour_rs_free_github_release_info(HarbourGitHubReleaseInfo result);
void harbour_rs_free_markdown_blocks(HarbourMarkdownBlockList result);
HarbourFfiStatus harbour_rs_peer_decode_client_name(const uint8_t peer_id[20],
    HarbourFfiByteView ext_client_version, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_ipc_encode_args(const HarbourFfiByteView* args, size_t args_len,
    size_t max_bytes, HarbourFfiBytes* out);
HarbourFfiStatus harbour_rs_ipc_decode_args(HarbourFfiByteView payload, size_t max_bytes,
    HarbourFfiBytesList* out);

#ifdef __cplusplus
}
#endif
