#include "session/rss_engine.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <regex>

#include "bencode/bencode.hpp"
#include "tracker/http_client.hpp"
#include "tracker/url.hpp"

namespace harbour {

namespace {

[[nodiscard]] std::string_view TrimSv(std::string_view sv) noexcept {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1U);
    }
    return sv;
}

[[nodiscard]] std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

[[nodiscard]] bool ContainsCaseInsensitive(std::string_view haystack,
                                           std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    const auto it = std::search(
        haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
    return it != haystack.end();
}

void AppendUtf8Codepoint(std::uint32_t cp, std::string& out) {
    if (cp == 0U || cp > 0x10FFFFU) {
        return;
    }
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

[[nodiscard]] std::string DecodeXmlEntities(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        if (input[i] != '&') {
            out.push_back(input[i]);
            ++i;
            continue;
        }
        const std::size_t semi = input.find(';', i + 1U);
        if (semi == std::string_view::npos || semi - i > 12U) {
            out.push_back(input[i]);
            ++i;
            continue;
        }
        const std::string_view ent = input.substr(i + 1U, semi - i - 1U);
        if (ent == "amp") {
            out.push_back('&');
        } else if (ent == "lt") {
            out.push_back('<');
        } else if (ent == "gt") {
            out.push_back('>');
        } else if (ent == "quot") {
            out.push_back('"');
        } else if (ent == "apos") {
            out.push_back('\'');
        } else if (ent.size() >= 2U && ent[0] == '#') {
            std::uint32_t cp = 0;
            bool ok = false;
            if (ent[1] == 'x' || ent[1] == 'X') {
                const auto [ptr, ec] =
                    std::from_chars(ent.data() + 2U, ent.data() + ent.size(), cp, 16);
                ok = (ec == std::errc{} && ptr == ent.data() + ent.size());
            } else {
                const auto [ptr, ec] =
                    std::from_chars(ent.data() + 1U, ent.data() + ent.size(), cp, 10);
                ok = (ec == std::errc{} && ptr == ent.data() + ent.size());
            }
            if (ok) {
                AppendUtf8Codepoint(cp, out);
            } else {
                out.append(input.substr(i, semi - i + 1U));
            }
        } else {
            out.append(input.substr(i, semi - i + 1U));
        }
        i = semi + 1U;
    }
    return out;
}

[[nodiscard]] std::string ExtractTextContent(std::string_view raw) {
    raw = TrimSv(raw);
    if (raw.empty()) {
        return {};
    }
    std::string out;
    std::size_t pos = 0;
    while (pos < raw.size()) {
        const std::size_t cdata = raw.find("<![CDATA[", pos);
        if (cdata == std::string_view::npos) {
            out += DecodeXmlEntities(raw.substr(pos));
            break;
        }
        if (cdata > pos) {
            out += DecodeXmlEntities(raw.substr(pos, cdata - pos));
        }
        const std::size_t cdata_end = raw.find("]]>", cdata + 9U);
        if (cdata_end == std::string_view::npos) {
            out += raw.substr(cdata + 9U);
            break;
        }
        out.append(raw.substr(cdata + 9U, cdata_end - (cdata + 9U)));
        pos = cdata_end + 3U;
    }
    return std::string(TrimSv(out));
}

[[nodiscard]] std::string ExtractAttribute(std::string_view tag_text, std::string_view attr_name) {
    const std::string lower_tag = ToLowerAscii(tag_text);
    const std::string lower_attr = ToLowerAscii(attr_name);
    std::size_t pos = 0;
    while (pos < lower_tag.size()) {
        const std::size_t found = lower_tag.find(lower_attr, pos);
        if (found == std::string_view::npos) {
            return {};
        }
        if (found > 0U && !std::isspace(static_cast<unsigned char>(lower_tag[found - 1U]))) {
            pos = found + 1U;
            continue;
        }
        std::size_t eq = found + lower_attr.size();
        while (eq < tag_text.size() && std::isspace(static_cast<unsigned char>(tag_text[eq]))) {
            ++eq;
        }
        if (eq >= tag_text.size() || tag_text[eq] != '=') {
            pos = found + 1U;
            continue;
        }
        ++eq;
        while (eq < tag_text.size() && std::isspace(static_cast<unsigned char>(tag_text[eq]))) {
            ++eq;
        }
        if (eq >= tag_text.size() || (tag_text[eq] != '"' && tag_text[eq] != '\'')) {
            pos = found + 1U;
            continue;
        }
        const char quote = tag_text[eq++];
        const std::size_t end_q = tag_text.find(quote, eq);
        if (end_q == std::string_view::npos) {
            return {};
        }
        return DecodeXmlEntities(tag_text.substr(eq, end_q - eq));
    }
    return {};
}

[[nodiscard]] std::vector<std::string_view> FindElements(std::string_view xml,
                                                         std::string_view tag) {
    std::vector<std::string_view> out;
    const std::string lower_xml = ToLowerAscii(xml);
    const std::string open_prefix = "<" + ToLowerAscii(tag);
    const std::string close_tag = "</" + ToLowerAscii(tag) + ">";

    std::size_t pos = 0;
    while (pos < lower_xml.size()) {
        const std::size_t start = lower_xml.find(open_prefix, pos);
        if (start == std::string_view::npos) {
            break;
        }
        const std::size_t after_name = start + open_prefix.size();
        if (after_name < lower_xml.size() && lower_xml[after_name] != '>' &&
            !std::isspace(static_cast<unsigned char>(lower_xml[after_name])) &&
            lower_xml[after_name] != '/') {
            pos = after_name;
            continue;
        }
        const std::size_t gt = lower_xml.find('>', after_name);
        if (gt == std::string_view::npos) {
            break;
        }
        if (gt > start && lower_xml[gt - 1U] == '/') {
            pos = gt + 1U;
            continue;
        }
        const std::size_t end = lower_xml.find(close_tag, gt + 1U);
        if (end == std::string_view::npos) {
            break;
        }
        out.push_back(xml.substr(gt + 1U, end - (gt + 1U)));
        pos = end + close_tag.size();
    }
    return out;
}

[[nodiscard]] std::string FindFirstElementText(std::string_view xml, std::string_view tag) {
    const auto elems = FindElements(xml, tag);
    if (elems.empty()) {
        return {};
    }
    return ExtractTextContent(elems.front());
}

[[nodiscard]] bool IsTorrentOrMagnetUrl(std::string_view url) noexcept {
    const std::string lower = ToLowerAscii(url);
    return lower.starts_with("magnet:") || lower.find(".torrent") != std::string::npos;
}

[[nodiscard]] bool IsDigits(std::string_view sv) noexcept {
    if (sv.empty()) {
        return false;
    }
    for (char c : sv) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

void CapVector(std::vector<std::string>& vec, std::size_t max_size) {
    if (vec.size() > max_size) {
        vec.erase(vec.begin(), vec.begin() + static_cast<std::ptrdiff_t>(vec.size() - max_size));
    }
}

} // namespace

Result<RssParsedFeed> ParseRssFeedXml(std::string_view xml) {
    xml = TrimSv(xml);
    if (xml.empty() || xml.find('<') == std::string_view::npos) {
        return MakeError(ErrorCode::ParseError, "RSS response is not valid XML");
    }

    const auto items = FindElements(xml, "item");
    const auto entries =
        items.empty() ? FindElements(xml, "entry") : std::vector<std::string_view>{};
    const bool is_atom = items.empty() && !entries.empty();
    if (items.empty() && entries.empty()) {
        const std::string lower = ToLowerAscii(xml);
        if (lower.find("<rss") == std::string::npos && lower.find("<feed") == std::string::npos &&
            lower.find("<channel") == std::string::npos) {
            return MakeError(ErrorCode::ParseError, "XML does not contain an RSS or Atom feed");
        }
    }

    RssParsedFeed feed;
    if (const auto channels = FindElements(xml, "channel"); !channels.empty()) {
        feed.title = FindFirstElementText(channels.front(), "title");
    } else {
        feed.title = FindFirstElementText(xml, "title");
    }

    const auto& nodes = is_atom ? entries : items;
    feed.articles.reserve(nodes.size());

    for (const std::string_view node : nodes) {
        RssArticle art;
        art.title = FindFirstElementText(node, "title");
        art.guid = FindFirstElementText(node, is_atom ? "id" : "guid");
        art.published = FindFirstElementText(node, is_atom ? "updated" : "pubDate");
        if (is_atom && art.published.empty()) {
            art.published = FindFirstElementText(node, "published");
        }

        std::string fallback_url;
        const std::string lower_node = ToLowerAscii(node);

        // Scan self-closing/opening <enclosure ...> and <link ...> tags
        std::size_t pos = 0;
        while (pos < lower_node.size()) {
            const std::size_t lt = lower_node.find('<', pos);
            if (lt == std::string_view::npos) {
                break;
            }
            const std::size_t gt = lower_node.find('>', lt + 1U);
            if (gt == std::string_view::npos) {
                break;
            }
            const std::string_view tag_raw = node.substr(lt + 1U, gt - lt - 1U);
            const std::string_view tag_low =
                std::string_view(lower_node).substr(lt + 1U, gt - lt - 1U);

            if (tag_low.starts_with("enclosure") &&
                (tag_low.size() == 9U || std::isspace(static_cast<unsigned char>(tag_low[9])))) {
                const std::string url = ExtractAttribute(tag_raw, "url");
                const std::string type = ToLowerAscii(ExtractAttribute(tag_raw, "type"));
                const std::string len_str = ExtractAttribute(tag_raw, "length");
                if (!len_str.empty()) {
                    std::uint64_t sz = 0;
                    const auto [ptr, ec] =
                        std::from_chars(len_str.data(), len_str.data() + len_str.size(), sz);
                    if (ec == std::errc{} && ptr == len_str.data() + len_str.size()) {
                        art.size_bytes = sz;
                    }
                }
                if (!url.empty()) {
                    if (IsTorrentOrMagnetUrl(url) || type == "application/x-bittorrent" ||
                        art.torrent_url.empty()) {
                        art.torrent_url = url;
                    }
                }
            } else if (tag_low.starts_with("link") &&
                       (tag_low.size() == 4U ||
                        std::isspace(static_cast<unsigned char>(tag_low[4])))) {
                const std::string href = ExtractAttribute(tag_raw, "href");
                const std::string type = ToLowerAscii(ExtractAttribute(tag_raw, "type"));
                const std::string rel = ToLowerAscii(ExtractAttribute(tag_raw, "rel"));
                const std::string len_str = ExtractAttribute(tag_raw, "length");
                if (!href.empty()) {
                    if (IsTorrentOrMagnetUrl(href) || type == "application/x-bittorrent" ||
                        rel == "enclosure") {
                        art.torrent_url = href;
                        if (!len_str.empty()) {
                            std::uint64_t sz = 0;
                            const auto [ptr, ec] = std::from_chars(
                                len_str.data(), len_str.data() + len_str.size(), sz);
                            if (ec == std::errc{} && ptr == len_str.data() + len_str.size()) {
                                art.size_bytes = sz;
                            }
                        }
                    } else if (fallback_url.empty()) {
                        fallback_url = href;
                    }
                }
            }
            pos = gt + 1U;
        }

        if (art.torrent_url.empty()) {
            const std::string link_text = FindFirstElementText(node, "link");
            if (!link_text.empty()) {
                art.torrent_url = link_text;
            } else {
                art.torrent_url = std::move(fallback_url);
            }
        }
        if (art.guid.empty()) {
            art.guid = !art.torrent_url.empty() ? art.torrent_url : art.title;
        }
        if (!art.title.empty() || !art.torrent_url.empty()) {
            feed.articles.push_back(std::move(art));
        }
    }

    return feed;
}

std::optional<std::string> ExtractEpisodeId(std::string_view title) {
    const std::string lower = ToLowerAscii(title);

    // SxxEyy (e.g., S01E02, s1e02)
    for (std::size_t i = 0; i < lower.size(); ++i) {
        if (lower[i] != 's') {
            continue;
        }
        if (i > 0U && std::isalnum(static_cast<unsigned char>(lower[i - 1U]))) {
            continue;
        }
        std::size_t p = i + 1U;
        while (p < lower.size() && std::isdigit(static_cast<unsigned char>(lower[p]))) {
            ++p;
        }
        if (p == i + 1U || p >= lower.size() || lower[p] != 'e') {
            continue;
        }
        const std::size_t e_start = p + 1U;
        std::size_t e_end = e_start;
        while (e_end < lower.size() && std::isdigit(static_cast<unsigned char>(lower[e_end]))) {
            ++e_end;
        }
        if (e_end == e_start) {
            continue;
        }
        int season = 0;
        int episode = 0;
        (void)std::from_chars(lower.data() + i + 1U, lower.data() + p, season);
        (void)std::from_chars(lower.data() + e_start, lower.data() + e_end, episode);
        return std::format("S{:02d}E{:02d}", season, episode);
    }

    // SxEE (e.g., 1x02)
    for (std::size_t i = 0; i < lower.size(); ++i) {
        if (lower[i] != 'x' || i == 0U ||
            !std::isdigit(static_cast<unsigned char>(lower[i - 1U]))) {
            continue;
        }
        std::size_t s_start = i;
        while (s_start > 0U && std::isdigit(static_cast<unsigned char>(lower[s_start - 1U]))) {
            --s_start;
        }
        if (s_start > 0U && std::isalnum(static_cast<unsigned char>(lower[s_start - 1U]))) {
            continue;
        }
        std::size_t e_start = i + 1U;
        std::size_t e_end = e_start;
        while (e_end < lower.size() && std::isdigit(static_cast<unsigned char>(lower[e_end]))) {
            ++e_end;
        }
        if (e_end == e_start ||
            (e_end < lower.size() && std::isalnum(static_cast<unsigned char>(lower[e_end])))) {
            continue;
        }
        int season = 0;
        int episode = 0;
        (void)std::from_chars(lower.data() + s_start, lower.data() + i, season);
        (void)std::from_chars(lower.data() + e_start, lower.data() + e_end, episode);
        return std::format("S{:02d}E{:02d}", season, episode);
    }

    // YYYY-MM-DD or YYYY.MM.DD
    for (std::size_t i = 0; i + 10U <= lower.size(); ++i) {
        const char sep = lower[i + 4U];
        if ((sep == '-' || sep == '.') && lower[i + 7U] == sep &&
            IsDigits(std::string_view(lower).substr(i, 4U)) &&
            IsDigits(std::string_view(lower).substr(i + 5U, 2U)) &&
            IsDigits(std::string_view(lower).substr(i + 8U, 2U))) {
            return std::format("{}-{}-{}", std::string_view(lower).substr(i, 4U),
                               std::string_view(lower).substr(i + 5U, 2U),
                               std::string_view(lower).substr(i + 8U, 2U));
        }
    }

    return std::nullopt;
}

bool MatchesRssRule(const RssRule& rule, std::string_view feed_url, const RssArticle& article) {
    if (!rule.enabled || article.torrent_url.empty()) {
        return false;
    }
    if (!rule.feed_url.empty() && rule.feed_url != feed_url) {
        return false;
    }

    if (rule.use_regex) {
        try {
            if (!rule.must_contain.empty()) {
                const std::regex re(rule.must_contain, std::regex::ECMAScript | std::regex::icase);
                if (!std::regex_search(article.title, re)) {
                    return false;
                }
            }
            if (!rule.must_not_contain.empty()) {
                const std::regex re_not(rule.must_not_contain,
                                        std::regex::ECMAScript | std::regex::icase);
                if (std::regex_search(article.title, re_not)) {
                    return false;
                }
            }
        } catch (const std::regex_error&) {
            return false;
        }
    } else {
        if (!rule.must_contain.empty() &&
            !ContainsCaseInsensitive(article.title, rule.must_contain)) {
            return false;
        }
        if (!rule.must_not_contain.empty() &&
            ContainsCaseInsensitive(article.title, rule.must_not_contain)) {
            return false;
        }
    }

    if (rule.smart_episode_filter) {
        if (const auto ep = ExtractEpisodeId(article.title); ep.has_value()) {
            if (std::ranges::find(rule.downloaded_episodes, *ep) !=
                rule.downloaded_episodes.end()) {
                return false;
            }
        }
    }

    return true;
}

RssRulePreviewResult EvaluateRssRulePreview(const RssRule& draft,
                                            std::span<const RssFeedSnapshot> feeds) {
    RssRulePreviewResult res;
    if (draft.use_regex) {
        try {
            if (!draft.must_contain.empty()) {
                (void)std::regex(draft.must_contain, std::regex::ECMAScript | std::regex::icase);
            }
            if (!draft.must_not_contain.empty()) {
                (void)std::regex(draft.must_not_contain,
                                 std::regex::ECMAScript | std::regex::icase);
            }
        } catch (const std::regex_error& ex) {
            res.regex_error = ex.what();
            return res;
        }
    }
    RssRule effective = draft;
    effective.enabled = true;
    for (const auto& feed : feeds) {
        if (!effective.feed_url.empty() && effective.feed_url != feed.url) {
            continue;
        }
        const std::string& fname = feed.name.empty() ? feed.url : feed.name;
        for (const auto& art : feed.articles) {
            ++res.total_evaluated;
            if (MatchesRssRule(effective, feed.url, art)) {
                res.matches.push_back(RssRulePreviewMatch{fname, art.title, art.downloaded});
            }
        }
    }
    return res;
}

std::vector<std::byte> EncodeRssState(const RssPersistedState& state) {
    BencodeList feeds_list;
    for (const auto& f : state.feeds) {
        if (f.url.empty()) {
            continue;
        }
        BencodeDict fd;
        fd.emplace("url", BencodeValue{f.url});
        fd.emplace("name", BencodeValue{f.name});
        fd.emplace("refresh_min", BencodeValue{static_cast<std::int64_t>(f.refresh_minutes)});
        fd.emplace("enabled", BencodeValue{std::int64_t{f.enabled ? 1 : 0}});
        BencodeList guids;
        std::vector<std::string> trimmed = f.seen_guids;
        CapVector(trimmed, 500U);
        for (const auto& g : trimmed) {
            if (!g.empty()) {
                guids.emplace_back(g);
            }
        }
        fd.emplace("seen_guids", BencodeValue{std::move(guids)});
        feeds_list.emplace_back(std::move(fd));
    }

    BencodeList rules_list;
    for (const auto& r : state.rules) {
        if (r.name.empty()) {
            continue;
        }
        BencodeDict rd;
        rd.emplace("name", BencodeValue{r.name});
        rd.emplace("enabled", BencodeValue{std::int64_t{r.enabled ? 1 : 0}});
        rd.emplace("feed_url", BencodeValue{r.feed_url});
        rd.emplace("must_contain", BencodeValue{r.must_contain});
        rd.emplace("must_not_contain", BencodeValue{r.must_not_contain});
        rd.emplace("use_regex", BencodeValue{std::int64_t{r.use_regex ? 1 : 0}});
        rd.emplace("smart_ep", BencodeValue{std::int64_t{r.smart_episode_filter ? 1 : 0}});
        rd.emplace("category", BencodeValue{r.category});
        rd.emplace("save_path", BencodeValue{r.save_path});
        rd.emplace("add_paused", BencodeValue{std::int64_t{r.add_paused ? 1 : 0}});
        BencodeList eps;
        std::vector<std::string> trimmed_eps = r.downloaded_episodes;
        CapVector(trimmed_eps, 500U);
        for (const auto& ep : trimmed_eps) {
            if (!ep.empty()) {
                eps.emplace_back(ep);
            }
        }
        rd.emplace("episodes", BencodeValue{std::move(eps)});
        rules_list.emplace_back(std::move(rd));
    }

    BencodeDict root;
    root.emplace("feeds", BencodeValue{std::move(feeds_list)});
    root.emplace("rules", BencodeValue{std::move(rules_list)});
    return EncodeBencode(BencodeValue{std::move(root)});
}

Result<RssPersistedState> DecodeRssState(std::span<const std::byte> data) {
    auto decoded = DecodeBencode(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "RSS state must be a Bencode dictionary");
    }

    RssPersistedState out;
    if (const auto fit = dict->find("feeds"); fit != dict->end() && fit->second.IsList()) {
        for (const auto& elem : *fit->second.AsList()) {
            const auto* fd = elem.AsDict();
            if (fd == nullptr) {
                continue;
            }
            RssFeedConfig f;
            if (const auto it = fd->find("url"); it != fd->end() && it->second.IsBytes()) {
                f.url = *it->second.AsBytes();
            }
            if (f.url.empty()) {
                continue;
            }
            if (const auto it = fd->find("name"); it != fd->end() && it->second.IsBytes()) {
                f.name = *it->second.AsBytes();
            }
            if (const auto it = fd->find("refresh_min"); it != fd->end() && it->second.IsInt()) {
                f.refresh_minutes =
                    static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
            }
            if (const auto it = fd->find("enabled"); it != fd->end() && it->second.IsInt()) {
                f.enabled = (*it->second.AsInt() != 0);
            }
            if (const auto it = fd->find("seen_guids"); it != fd->end() && it->second.IsList()) {
                for (const auto& g : *it->second.AsList()) {
                    if (const auto* gs = g.AsBytes(); gs != nullptr && !gs->empty()) {
                        f.seen_guids.push_back(*gs);
                    }
                }
            }
            out.feeds.push_back(std::move(f));
        }
    }

    if (const auto rit = dict->find("rules"); rit != dict->end() && rit->second.IsList()) {
        for (const auto& elem : *rit->second.AsList()) {
            const auto* rd = elem.AsDict();
            if (rd == nullptr) {
                continue;
            }
            RssRule r;
            if (const auto it = rd->find("name"); it != rd->end() && it->second.IsBytes()) {
                r.name = *it->second.AsBytes();
            }
            if (r.name.empty()) {
                continue;
            }
            if (const auto it = rd->find("enabled"); it != rd->end() && it->second.IsInt()) {
                r.enabled = (*it->second.AsInt() != 0);
            }
            if (const auto it = rd->find("feed_url"); it != rd->end() && it->second.IsBytes()) {
                r.feed_url = *it->second.AsBytes();
            }
            if (const auto it = rd->find("must_contain"); it != rd->end() && it->second.IsBytes()) {
                r.must_contain = *it->second.AsBytes();
            }
            if (const auto it = rd->find("must_not_contain");
                it != rd->end() && it->second.IsBytes()) {
                r.must_not_contain = *it->second.AsBytes();
            }
            if (const auto it = rd->find("use_regex"); it != rd->end() && it->second.IsInt()) {
                r.use_regex = (*it->second.AsInt() != 0);
            }
            if (const auto it = rd->find("smart_ep"); it != rd->end() && it->second.IsInt()) {
                r.smart_episode_filter = (*it->second.AsInt() != 0);
            }
            if (const auto it = rd->find("category"); it != rd->end() && it->second.IsBytes()) {
                r.category = *it->second.AsBytes();
            }
            if (const auto it = rd->find("save_path"); it != rd->end() && it->second.IsBytes()) {
                r.save_path = *it->second.AsBytes();
            }
            if (const auto it = rd->find("add_paused"); it != rd->end() && it->second.IsInt()) {
                r.add_paused = (*it->second.AsInt() != 0);
            }
            if (const auto it = rd->find("episodes"); it != rd->end() && it->second.IsList()) {
                for (const auto& ep : *it->second.AsList()) {
                    if (const auto* es = ep.AsBytes(); es != nullptr && !es->empty()) {
                        r.downloaded_episodes.push_back(*es);
                    }
                }
            }
            out.rules.push_back(std::move(r));
        }
    }

    return out;
}

RssManager::RssManager(WakeCallback wake_callback)
    : wake_callback_(std::move(wake_callback)), pool_(4U) {}

RssManager::~RssManager() noexcept {
    RequestStop();
    pool_.Shutdown();
}

void RssManager::UpdateNetworkConfig(ProxySettings proxy, std::shared_ptr<const IpFilter> ip_filter,
                                     bool filter_trackers, BindConfig bind_cfg) {
    std::scoped_lock lock(config_mutex_);
    proxy_ = std::move(proxy);
    ip_filter_ = std::move(ip_filter);
    filter_trackers_ = filter_trackers;
    bind_cfg_ = std::move(bind_cfg);
}

void RssManager::RequestFeedFetch(std::string feed_url, std::chrono::milliseconds timeout) {
    if (feed_url.empty() || stop_requested_.load(std::memory_order_relaxed)) {
        return;
    }

    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    bool filter_trackers_copy = false;
    BindConfig bind_copy;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        filter_trackers_copy = filter_trackers_;
        bind_copy = bind_cfg_;
    }

    pool_.Enqueue([this, url = std::move(feed_url), timeout, stop_flag = stop_flag_,
                   proxy = std::move(proxy_copy), ip_filter = std::move(filter_copy),
                   filter_trackers = filter_trackers_copy, bind_cfg = bind_copy]() mutable {
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        Result<RssParsedFeed> parsed = MakeError(ErrorCode::NetworkError, "RSS fetch aborted");
        if (bind_cfg.IsBlocked()) {
            parsed = MakeError(ErrorCode::NetworkError, "RSS halted by interface kill-switch");
        } else {
            const ProxySettings* p_ptr = proxy.enabled ? &proxy : nullptr;
            const IpFilter* f_ptr = (filter_trackers && ip_filter) ? ip_filter.get() : nullptr;
            const BindConfig* b_ptr = bind_cfg.restricted ? &bind_cfg : nullptr;
            auto resp = HttpClient::Get(url, timeout, 3, p_ptr, f_ptr, b_ptr);
            if (!resp) {
                parsed = std::unexpected(resp.error());
            } else if (resp->status_code < 200 || resp->status_code >= 300) {
                parsed = MakeError(ErrorCode::NetworkError,
                                   std::format("HTTP status {}", resp->status_code));
            } else {
                const std::string_view body_sv(reinterpret_cast<const char*>(resp->body.data()),
                                               resp->body.size());
                parsed = ParseRssFeedXml(body_sv);
            }
        }
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        {
            std::scoped_lock lock(results_mutex_);
            fetch_results_.push_back(RssFetchResult{std::move(url), std::move(parsed)});
        }
        if (wake_callback_) {
            wake_callback_();
        }
    });
}

void RssManager::RequestTorrentDownload(std::string feed_url, std::string guid,
                                        std::string torrent_url, std::string category,
                                        std::string save_path, bool add_paused,
                                        std::chrono::milliseconds timeout) {
    if (torrent_url.empty() || stop_requested_.load(std::memory_order_relaxed)) {
        return;
    }

    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    bool filter_trackers_copy = false;
    BindConfig bind_copy;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        filter_trackers_copy = filter_trackers_;
        bind_copy = bind_cfg_;
    }

    pool_.Enqueue([this, feed_url = std::move(feed_url), guid = std::move(guid),
                   torrent_url = std::move(torrent_url), category = std::move(category),
                   save_path = std::move(save_path), add_paused, timeout, stop_flag = stop_flag_,
                   proxy = std::move(proxy_copy), ip_filter = std::move(filter_copy),
                   filter_trackers = filter_trackers_copy, bind_cfg = bind_copy]() mutable {
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        Result<std::variant<std::vector<std::byte>, std::string>> target =
            MakeError(ErrorCode::NetworkError, "RSS torrent fetch aborted");
        if (bind_cfg.IsBlocked()) {
            target = MakeError(ErrorCode::NetworkError, "RSS halted by interface kill-switch");
        } else {
            const ProxySettings* p_ptr = proxy.enabled ? &proxy : nullptr;
            const IpFilter* f_ptr = (filter_trackers && ip_filter) ? ip_filter.get() : nullptr;
            const BindConfig* b_ptr = bind_cfg.restricted ? &bind_cfg : nullptr;
            auto resp = HttpClient::Get(ResolveUrlReference(feed_url, torrent_url), timeout, 3,
                                        p_ptr, f_ptr, b_ptr);
            if (!resp) {
                target = std::unexpected(resp.error());
            } else if (resp->status_code >= 200 && resp->status_code < 300) {
                const auto body = resp->body.empty()
                                      ? std::string_view{}
                                      : TrimSv({reinterpret_cast<const char*>(resp->body.data()),
                                                resp->body.size()});
                if (body.starts_with("magnet:?"))
                    target = std::string(body);
                else
                    target = std::move(resp->body);
            } else {
                const auto location = resp->headers.find("location");
                if (resp->status_code >= 300 && resp->status_code < 400 &&
                    location != resp->headers.end() && location->second.starts_with("magnet:?")) {
                    target = location->second;
                } else {
                    target = MakeError(ErrorCode::NetworkError,
                                       std::format("HTTP status {}", resp->status_code));
                }
            }
        }
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        {
            std::scoped_lock lock(results_mutex_);
            download_results_.push_back(RssTorrentDownloadResult{
                .feed_url = std::move(feed_url),
                .guid = std::move(guid),
                .category = std::move(category),
                .save_path = std::move(save_path),
                .add_paused = add_paused,
                .target = std::move(target),
            });
        }
        if (wake_callback_) {
            wake_callback_();
        }
    });
}

std::vector<RssFetchResult> RssManager::PopFetchResults() {
    std::scoped_lock lock(results_mutex_);
    std::vector<RssFetchResult> out;
    out.swap(fetch_results_);
    return out;
}

std::vector<RssTorrentDownloadResult> RssManager::PopDownloadResults() {
    std::scoped_lock lock(results_mutex_);
    std::vector<RssTorrentDownloadResult> out;
    out.swap(download_results_);
    return out;
}

} // namespace harbour
