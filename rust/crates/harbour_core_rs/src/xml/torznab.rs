use crate::error::{Error, Result};
use crate::xml::{check_depth, prepare_xml};

const MAX_ROWS: usize = 2000;
const MAX_CATEGORIES: usize = 1024;
const MAX_ATTRS: usize = 128;

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TorznabCategory {
    pub id: u32,
    pub name: String,
}

#[derive(Debug, Clone, PartialEq, Default)]
pub struct TorznabResult {
    pub title: String,
    pub indexer_name: String,
    pub indexer_id: String,
    pub download_url: String,
    pub magnet_url: String,
    pub info_hash: String,
    pub category: String,
    pub published: String,
    pub size_bytes: u64,
    pub seeders: u32,
    pub peers: u32,
    pub download_volume_factor: f64,
}

fn has_error_or_too_many_attrs(doc: &roxmltree::Document<'_>) -> bool {
    for node in doc.descendants() {
        if node.is_element() {
            if node.tag_name().name() == "error" {
                return true;
            }
            if node.attributes().count() >= MAX_ATTRS {
                return true;
            }
        }
    }
    false
}

fn element_full_name<'a>(node: roxmltree::Node<'a, 'a>, raw_xml: &'a str) -> &'a str {
    let range = node.range();
    let slice = &raw_xml[range.start..range.end];
    if let Some(after_lt) = slice.strip_prefix('<') {
        let end = after_lt
            .find(|c: char| c.is_ascii_whitespace() || c == '>' || c == '/')
            .unwrap_or(after_lt.len());
        &after_lt[..end]
    } else {
        node.tag_name().name()
    }
}

fn set_link(row: &mut TorznabResult, url: &str, preferred: bool) {
    if url.starts_with("magnet:?") {
        row.magnet_url = url.to_string();
    } else if !url.is_empty() && (preferred || row.download_url.is_empty()) {
        row.download_url = url.to_string();
    }
}

fn node_text(node: roxmltree::Node<'_, '_>) -> String {
    let mut out = String::new();
    for c in node.children() {
        if let Some(t) = c.text() {
            out.push_str(t);
        }
    }
    out
}

fn inject_missing_torznab_xmlns(text: &str) -> Option<String> {
    let rss_pos = text.find("<rss")?;
    let after = rss_pos + 4;
    let next_ch = text[after..].chars().next()?;
    if !next_ch.is_ascii_whitespace() && next_ch != '>' {
        return None;
    }
    let gt = text[after..].find('>')? + after;
    let open_tag = &text[rss_pos..gt];
    let mut extra = String::new();
    if text.contains("<torznab:") && !open_tag.contains("xmlns:torznab=") {
        extra.push_str(r#" xmlns:torznab="http://torznab.com/schemas/2015/feed""#);
    }
    if text.contains("<newznab:") && !open_tag.contains("xmlns:newznab=") {
        extra.push_str(r#" xmlns:newznab="http://www.newznab.com/DTD/2010/feeds/attributes/""#);
    }
    if extra.is_empty() {
        return None;
    }
    let mut patched = String::with_capacity(text.len() + extra.len());
    patched.push_str(&text[..gt]);
    patched.push_str(&extra);
    patched.push_str(&text[gt..]);
    Some(patched)
}

pub fn parse_torznab_feed(
    xml: &[u8],
    indexer_id: &str,
    indexer_name: &str,
) -> Result<Vec<TorznabResult>> {
    let raw_text = prepare_xml(xml).ok_or_else(|| Error::parse("Invalid Torznab feed"))?;
    let opt = roxmltree::ParsingOptions {
        allow_dtd: false,
        nodes_limit: 100_000,
    };
    let patched;
    let (doc, text) = match roxmltree::Document::parse_with_options(raw_text, opt) {
        Ok(d) => (d, raw_text),
        Err(roxmltree::Error::UnknownNamespace(_, _)) => {
            patched = inject_missing_torznab_xmlns(raw_text)
                .ok_or_else(|| Error::parse("Invalid Torznab feed"))?;
            let d = roxmltree::Document::parse_with_options(&patched, opt)
                .map_err(|_| Error::parse("Invalid Torznab feed"))?;
            (d, patched.as_str())
        }
        Err(_) => return Err(Error::parse("Invalid Torznab feed")),
    };
    if !check_depth(&doc) || has_error_or_too_many_attrs(&doc) {
        return Err(Error::parse("Invalid Torznab feed"));
    }
    let root = doc.root_element();
    if root.tag_name().name() != "rss" {
        return Err(Error::parse("Invalid Torznab feed"));
    }
    let channel = root
        .children()
        .find(|c| c.is_element() && c.tag_name().name() == "channel")
        .ok_or_else(|| Error::parse("Invalid Torznab feed"))?;

    let mut rows = Vec::new();
    for item in channel
        .children()
        .filter(|c| c.is_element() && c.tag_name().name() == "item")
    {
        if rows.len() >= MAX_ROWS {
            break;
        }
        let mut row = TorznabResult {
            download_volume_factor: 1.0,
            ..Default::default()
        };
        for node in item.children().filter(|c| c.is_element()) {
            let full = element_full_name(node, text);
            let raw_text = node_text(node);
            let (key, value) = if full == "torznab:attr" || full == "newznab:attr" {
                let k = node.attribute("name").unwrap_or("");
                let v = node.attribute("value").unwrap_or("").trim();
                (k, v.to_string())
            } else {
                (full, raw_text.trim().to_string())
            };
            match key {
                "title" => row.title = value,
                "pubDate" => row.published = value,
                "link" => set_link(&mut row, &value, false),
                "enclosure" => {
                    if let Some(u) = node.attribute("url") {
                        set_link(&mut row, u, true);
                    }
                    if row.size_bytes == 0
                        && let Some(l) = node.attribute("length")
                        && let Ok(sz) = l.parse::<u64>()
                    {
                        row.size_bytes = sz;
                    }
                }
                "magneturl" => set_link(&mut row, &value, true),
                "infohash" => row.info_hash = value,
                "category" => {
                    if row.category.is_empty() {
                        row.category = value;
                    }
                }
                "size" => {
                    if let Ok(sz) = value.parse::<u64>() {
                        row.size_bytes = sz;
                    }
                }
                "seeders" => {
                    if let Ok(s) = value.parse::<u32>() {
                        row.seeders = s;
                    }
                }
                "peers" => {
                    if let Ok(p) = value.parse::<u32>() {
                        row.peers = p;
                    }
                }
                "downloadvolumefactor" => {
                    if let Ok(f) = value.parse::<f64>()
                        && f.is_finite()
                        && f >= 0.0
                    {
                        row.download_volume_factor = f;
                    }
                }
                _ => {}
            }
        }
        if !row.title.is_empty() {
            row.indexer_id = indexer_id.to_string();
            row.indexer_name = indexer_name.to_string();
            rows.push(row);
        }
    }
    Ok(rows)
}

pub fn parse_torznab_caps(xml: &[u8]) -> Result<Vec<TorznabCategory>> {
    let text = prepare_xml(xml).ok_or_else(|| Error::parse("Invalid Torznab capabilities"))?;
    let opt = roxmltree::ParsingOptions {
        allow_dtd: false,
        nodes_limit: 50_000,
    };
    let doc = roxmltree::Document::parse_with_options(text, opt)
        .map_err(|_| Error::parse("Invalid Torznab capabilities"))?;
    if !check_depth(&doc) || has_error_or_too_many_attrs(&doc) {
        return Err(Error::parse("Invalid Torznab capabilities"));
    }
    let root = doc.root_element();
    if root.tag_name().name() != "caps" {
        return Err(Error::parse("Invalid Torznab capabilities"));
    }

    let mut categories = Vec::new();
    let mut children = Vec::new();
    for cats_node in root
        .children()
        .filter(|c| c.is_element() && c.tag_name().name() == "categories")
    {
        for cat in cats_node
            .children()
            .filter(|c| c.is_element() && c.tag_name().name() == "category")
        {
            if categories.len() + children.len() >= MAX_CATEGORIES {
                break;
            }
            if let (Some(id_s), Some(name)) = (cat.attribute("id"), cat.attribute("name"))
                && let Ok(id) = id_s.parse::<u32>()
                && id != 0
                && !name.is_empty()
                && name.len() <= 256
            {
                categories.push(TorznabCategory {
                    id,
                    name: name.to_string(),
                });
            }
            for sub in cat
                .children()
                .filter(|c| c.is_element() && c.tag_name().name() == "subcat")
            {
                if categories.len() + children.len() >= MAX_CATEGORIES {
                    break;
                }
                if let (Some(id_s), Some(name)) = (sub.attribute("id"), sub.attribute("name"))
                    && let Ok(id) = id_s.parse::<u32>()
                    && id != 0
                    && !name.is_empty()
                    && name.len() <= 256
                {
                    children.push(TorznabCategory {
                        id,
                        name: name.to_string(),
                    });
                }
            }
        }
    }
    categories.extend(children);
    Ok(categories)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_torznab_feed_and_caps() {
        let feed_xml = br#"<?xml version="1.0" encoding="UTF-8"?>
        <rss version="2.0" xmlns:torznab="http://torznab.com/schemas/2015/feed">
          <channel>
            <item>
              <title>Debian ISO</title>
              <enclosure url="magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567" length="700000000"/>
              <torznab:attr name="seeders" value="42"/>
              <torznab:attr name="peers" value="50"/>
              <torznab:attr name="downloadvolumefactor" value="0"/>
            </item>
          </channel>
        </rss>"#;
        let rows = parse_torznab_feed(feed_xml, "idx1", "MyIndexer").unwrap();
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].seeders, 42);
        assert_eq!(rows[0].peers, 50);
        assert_eq!(rows[0].download_volume_factor, 0.0);

        let caps_xml = br#"<caps><categories>
          <category id="2000" name="Movies"><subcat id="2040" name="HD"/></category>
        </categories></caps>"#;
        let caps = parse_torznab_caps(caps_xml).unwrap();
        assert_eq!(caps.len(), 2);
        assert_eq!(caps[0].id, 2000);
        assert_eq!(caps[1].id, 2040);

        assert!(parse_torznab_feed(b"<error code=\"100\"/>", "i", "n").is_err());
    }
}
