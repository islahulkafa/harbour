#![forbid(unsafe_code)]

pub mod bencode;
pub mod crypto;
pub mod error;
pub mod extension_protocol;
pub mod http_client;
pub mod inflate;
pub mod ip_filter;
pub mod ipc_codec;
pub mod krpc_codec;
pub mod lan;
pub mod magnet;
pub mod peer_client_id;
pub mod peer_codec;
pub mod proxy;
pub mod resume_data;
pub mod torrent_meta;
pub mod tracker;
pub mod update_checker;
pub mod url;
pub mod utp_codec;
pub mod xml;

pub use error::{Error, ErrorCode, Result};
