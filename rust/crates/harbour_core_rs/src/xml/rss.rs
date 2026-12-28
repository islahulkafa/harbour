use crate::error::{Error, Result};
use crate::xml::{check_depth, prepare_xml};

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct RssArticle {
    pub guid: String,
    pub title: String,
    pub torrent_url: String,
    pub published: String,
    pub size_bytes: u64,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct RssParsedFeed {
    pub title: String,
    pub articles: Vec<RssArticle>,
}

fn is_torrent_or_magnet_url(url: &str) -> bool {
    let lower = url.to_ascii_lowercase();
    lower.starts_with("magnet:") || lower.contains(".torrent")
}

fn child_text(node: roxmltree::Node<'_, '_>, name: &str) -> String {
    node.children()
        .find(|c| c.is_element() && c.tag_name().name().eq_ignore_ascii_case(name))
        .map(|c| {
            let mut out = String::new();
            for t in c.children() {
                if let Some(s) = t.text() {
                    out.push_str(s);
                }
            }
            out.trim().to_string()
        })
        .unwrap_or_default()
}

fn attr_ci<'a>(node: roxmltree::Node<'a, 'a>, name: &str) -> Option<&'a str> {
    node.attributes()
        .find(|a| a.name().eq_ignore_ascii_case(name))
        .map(|a| a.value())
}

pub fn parse_rss_feed_xml(xml: &[u8]) -> Result<RssParsedFeed> {
    let text = prepare_xml(xml).ok_or_else(|| Error::parse("RSS response is not valid XML"))?;
    let trimmed = text.trim();
    if trimmed.is_empty() {
        return Err(Error::parse("RSS response is not valid XML"));
    }

    let doc = roxmltree::Document::parse(trimmed)
        .map_err(|_| Error::parse("RSS response is not valid XML"))?;
    if !check_depth(&doc) {
        return Err(Error::parse("RSS XML nesting depth exceeds maximum"));
    }

    let root = doc.root_element();
    let root_name = root.tag_name().name();
    let is_rss_or_channel =
        root_name.eq_ignore_ascii_case("rss") || root_name.eq_ignore_ascii_case("channel");
    let is_atom_root = root_name.eq_ignore_ascii_case("feed");
    if !is_rss_or_channel && !is_atom_root {
        return Err(Error::parse("XML does not contain an RSS or Atom feed"));
    }

    let channel = if root_name.eq_ignore_ascii_case("channel") {
        Some(root)
    } else {
        root.children()
            .find(|c| c.is_element() && c.tag_name().name().eq_ignore_ascii_case("channel"))
    };

    let items: Vec<_> = if let Some(ch) = channel {
        ch.children()
            .filter(|c| c.is_element() && c.tag_name().name().eq_ignore_ascii_case("item"))
            .collect()
    } else {
        Vec::new()
    };

    let entries: Vec<_> = if items.is_empty() {
        root.children()
            .filter(|c| c.is_element() && c.tag_name().name().eq_ignore_ascii_case("entry"))
            .collect()
    } else {
        Vec::new()
    };

    let is_atom = items.is_empty() && (!entries.is_empty() || is_atom_root);
    let mut feed = RssParsedFeed {
        title: if let Some(ch) = channel {
            child_text(ch, "title")
        } else {
            child_text(root, "title")
        },
        articles: Vec::new(),
    };

    let nodes = if is_atom { &entries } else { &items };
    feed.articles.reserve(nodes.len());

    for &node in nodes {
        let mut art = RssArticle {
            title: child_text(node, "title"),
            guid: child_text(node, if is_atom { "id" } else { "guid" }),
            published: child_text(node, if is_atom { "updated" } else { "pubDate" }),
            torrent_url: String::new(),
            size_bytes: 0,
        };
        if is_atom && art.published.is_empty() {
            art.published = child_text(node, "published");
        }

        let mut fallback_url = String::new();
        for child in node.children().filter(|c| c.is_element()) {
            let tag = child.tag_name().name();
            if tag.eq_ignore_ascii_case("enclosure") {
                if let Some(len_str) = attr_ci(child, "length")
                    && let Ok(sz) = len_str.trim().parse::<u64>()
                {
                    art.size_bytes = sz;
                }
                if let Some(url) = attr_ci(child, "url")
                    .map(str::trim)
                    .filter(|s| !s.is_empty())
                {
                    let typ = attr_ci(child, "type").unwrap_or("").to_ascii_lowercase();
                    if is_torrent_or_magnet_url(url)
                        || typ == "application/x-bittorrent"
                        || art.torrent_url.is_empty()
                    {
                        art.torrent_url = url.to_string();
                    }
                }
            } else if tag.eq_ignore_ascii_case("link")
                && let Some(href) = attr_ci(child, "href")
                    .map(str::trim)
                    .filter(|s| !s.is_empty())
            {
                let typ = attr_ci(child, "type").unwrap_or("").to_ascii_lowercase();
                let rel = attr_ci(child, "rel").unwrap_or("").to_ascii_lowercase();
                if is_torrent_or_magnet_url(href)
                    || typ == "application/x-bittorrent"
                    || rel == "enclosure"
                {
                    art.torrent_url = href.to_string();
                    if let Some(len_str) = attr_ci(child, "length")
                        && let Ok(sz) = len_str.trim().parse::<u64>()
                    {
                        art.size_bytes = sz;
                    }
                } else if fallback_url.is_empty() {
                    fallback_url = href.to_string();
                }
            }
        }

        if art.torrent_url.is_empty() {
            let link_text = child_text(node, "link");
            if !link_text.is_empty() {
                art.torrent_url = link_text;
            } else {
                art.torrent_url = fallback_url;
            }
        }
        if art.guid.is_empty() {
            art.guid = if !art.torrent_url.is_empty() {
                art.torrent_url.clone()
            } else {
                art.title.clone()
            };
        }
        if !art.title.empty_compat() || !art.torrent_url.is_empty() {
            feed.articles.push(art);
        }
    }

    Ok(feed)
}

trait StrCompat {
    fn empty_compat(&self) -> bool;
}
impl StrCompat for String {
    fn empty_compat(&self) -> bool {
        self.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_rss_and_atom_feeds() {
        let rss = br#"<?xml version="1.0"?>
        <rss version="2.0"><channel><title>Linux ISOs</title>
        <item><title>Ubuntu 24.04</title><guid>u24</guid>
        <enclosure url="https://example.com/u24.torrent" length="12345" type="application/x-bittorrent"/>
        </item></channel></rss>"#;
        let feed = parse_rss_feed_xml(rss).unwrap();
        assert_eq!(feed.title, "Linux ISOs");
        assert_eq!(feed.articles.len(), 1);
        assert_eq!(feed.articles[0].size_bytes, 12345);
        assert_eq!(
            feed.articles[0].torrent_url,
            "https://example.com/u24.torrent"
        );

        assert!(parse_rss_feed_xml(b"<rss><unclosed>").is_err());
        assert!(parse_rss_feed_xml(b"<html></html>").is_err());
    }
}
