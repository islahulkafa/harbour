pub mod rss;
pub mod torznab;

pub const MAX_XML_BYTES: usize = 8 * 1024 * 1024;
pub const MAX_XML_DEPTH: usize = 64;

pub(crate) fn prepare_xml(xml: &[u8]) -> Option<&str> {
    if xml.len() > MAX_XML_BYTES || xml.contains(&0) {
        return None;
    }
    let text = std::str::from_utf8(xml).ok()?;
    Some(text.strip_prefix('\u{FEFF}').unwrap_or(text))
}

pub(crate) fn check_depth(doc: &roxmltree::Document<'_>) -> bool {
    let mut stack = vec![(doc.root(), 0usize)];
    while let Some((node, depth)) = stack.pop() {
        if depth > MAX_XML_DEPTH {
            return false;
        }
        for child in node.children() {
            if child.is_element() {
                stack.push((child, depth + 1));
            }
        }
    }
    true
}
