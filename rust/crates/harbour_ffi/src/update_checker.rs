use std::panic::catch_unwind;
use std::ptr::{null_mut, write};

use harbour_core_rs::Error;
use harbour_core_rs::update_checker::{
    SemVer, compare_semver, is_update_available, parse_github_release_json,
    parse_release_notes_markdown, parse_semver,
};

use crate::{
    HarbourFfiByteView, HarbourFfiBytes, HarbourFfiStatus, ffi_boundary, ffi_bytes,
    harbour_rs_free_bytes, into_raw_vec, take_raw_vec,
};

#[repr(C)]
pub struct HarbourSemVer {
    pub major: u32,
    pub minor: u32,
    pub patch: u32,
    pub prerelease: HarbourFfiBytes,
}

#[repr(C)]
pub struct HarbourGitHubReleaseInfo {
    pub tag_name: HarbourFfiBytes,
    pub version: HarbourFfiBytes,
    pub name: HarbourFfiBytes,
    pub html_url: HarbourFfiBytes,
    pub body: HarbourFfiBytes,
    pub installer_url: HarbourFfiBytes,
    pub portable_url: HarbourFfiBytes,
    pub draft: bool,
    pub prerelease: bool,
}

#[repr(C)]
pub struct HarbourMarkdownSpan {
    pub text: HarbourFfiBytes,
    pub style: u8,
}

#[repr(C)]
pub struct HarbourMarkdownBlock {
    pub kind: u8,
    pub spans: *mut HarbourMarkdownSpan,
    pub len: usize,
    pub cap: usize,
}

#[repr(C)]
pub struct HarbourMarkdownBlockList {
    pub items: *mut HarbourMarkdownBlock,
    pub len: usize,
    pub cap: usize,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_semver_parse(
    text: HarbourFfiByteView,
    out_found: *mut bool,
    out: *mut HarbourSemVer,
) -> HarbourFfiStatus {
    if out_found.is_null() {
        return HarbourFfiStatus::InvalidArgument;
    }
    unsafe {
        ffi_boundary(out, null_mut(), || {
            let input = ffi_bytes(text)?;
            let parsed = parse_semver(input);
            let result = match parsed {
                Some(version) => HarbourSemVer {
                    major: version.major,
                    minor: version.minor,
                    patch: version.patch,
                    prerelease: HarbourFfiBytes::from_vec(version.prerelease.to_vec()),
                },
                None => HarbourSemVer {
                    major: 0,
                    minor: 0,
                    patch: 0,
                    prerelease: HarbourFfiBytes::empty(),
                },
            };
            write(out_found, parsed.is_some());
            Ok(result)
        })
    }
}

unsafe fn borrow_semver(raw: &HarbourSemVer) -> harbour_core_rs::Result<SemVer<'_>> {
    Ok(SemVer {
        major: raw.major,
        minor: raw.minor,
        patch: raw.patch,
        prerelease: unsafe {
            ffi_bytes(HarbourFfiByteView {
                data: raw.prerelease.data,
                len: raw.prerelease.len,
            })?
        },
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_semver_compare(
    a: *const HarbourSemVer,
    b: *const HarbourSemVer,
) -> i32 {
    catch_unwind(|| {
        let (Some(a), Some(b)) = (unsafe { a.as_ref() }, unsafe { b.as_ref() }) else {
            return 0;
        };
        match (unsafe { borrow_semver(a) }, unsafe { borrow_semver(b) }) {
            (Ok(a), Ok(b)) => compare_semver(&a, &b) as i32,
            _ => 0,
        }
    })
    .unwrap_or_default()
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_semver_is_update_available(
    current: HarbourFfiByteView,
    latest_tag: HarbourFfiByteView,
) -> bool {
    catch_unwind(|| {
        match (unsafe { ffi_bytes(current) }, unsafe {
            ffi_bytes(latest_tag)
        }) {
            (Ok(current), Ok(latest_tag)) => is_update_available(current, latest_tag),
            _ => false,
        }
    })
    .unwrap_or_default()
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_github_release_parse(
    json: HarbourFfiByteView,
    default_url: HarbourFfiByteView,
    out: *mut HarbourGitHubReleaseInfo,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            let json = ffi_bytes(json)?;
            let default_url = str::from_utf8(ffi_bytes(default_url)?)
                .map_err(|_| Error::invalid_argument("Default releases URL is not UTF-8"))?;
            let release = parse_github_release_json(json, default_url)?;
            Ok(HarbourGitHubReleaseInfo {
                tag_name: HarbourFfiBytes::from_string(release.tag_name),
                version: HarbourFfiBytes::from_string(release.version),
                name: HarbourFfiBytes::from_string(release.name),
                html_url: HarbourFfiBytes::from_string(release.html_url),
                body: HarbourFfiBytes::from_string(release.body),
                installer_url: HarbourFfiBytes::from_string(release.installer_url),
                portable_url: HarbourFfiBytes::from_string(release.portable_url),
                draft: release.draft,
                prerelease: release.prerelease,
            })
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_release_notes_parse(
    markdown: HarbourFfiByteView,
    out: *mut HarbourMarkdownBlockList,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, null_mut(), || {
            let blocks = parse_release_notes_markdown(ffi_bytes(markdown)?);
            let (items, len, cap) = into_raw_vec(
                blocks
                    .into_iter()
                    .map(|block| {
                        let (spans, len, cap) = into_raw_vec(
                            block
                                .spans
                                .into_iter()
                                .map(|span| HarbourMarkdownSpan {
                                    text: HarbourFfiBytes::from_vec(span.text),
                                    style: span.style as u8,
                                })
                                .collect(),
                        );
                        HarbourMarkdownBlock {
                            kind: block.kind as u8,
                            spans,
                            len,
                            cap,
                        }
                    })
                    .collect(),
            );
            Ok(HarbourMarkdownBlockList { items, len, cap })
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_semver(version: HarbourSemVer) {
    unsafe { harbour_rs_free_bytes(version.prerelease) };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_github_release_info(release: HarbourGitHubReleaseInfo) {
    unsafe {
        harbour_rs_free_bytes(release.tag_name);
        harbour_rs_free_bytes(release.version);
        harbour_rs_free_bytes(release.name);
        harbour_rs_free_bytes(release.html_url);
        harbour_rs_free_bytes(release.body);
        harbour_rs_free_bytes(release.installer_url);
        harbour_rs_free_bytes(release.portable_url);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_markdown_blocks(list: HarbourMarkdownBlockList) {
    unsafe {
        for block in take_raw_vec(list.items, list.len, list.cap) {
            for span in take_raw_vec(block.spans, block.len, block.cap) {
                harbour_rs_free_bytes(span.text);
            }
        }
    }
}
