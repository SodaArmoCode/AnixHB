#pragma once

#include <optional>
#include <string>
#include <vector>

namespace newpipe {

struct Kiosk {
    std::string id;
    std::string title;
};

struct StreamItem {
    std::string id;
    std::string url;
    std::string title;
    std::string channel_name;
    std::string channel_url;
    std::string channel_id;
    std::string thumbnail_url;
    std::string channel_avatar_url;
    std::string duration_text;
    std::string view_count_text;
    std::string published_text;
    bool is_live = false;
    bool is_playlist = false;
    std::string reel_sequence;
};

struct CommentItem {
    std::string author_name;
    std::string author_url;
    std::string author_thumbnail_url;
    std::string body;
    std::string published_text;
    std::string like_count_text;
    std::string reply_count_text;
    bool is_verified = false;
    bool is_creator = false;
    std::string pinned_text;
    std::string replies_token;
};

struct ChannelTab {
    std::string title;
    std::string params;
};

struct ChannelInfo {
    std::string id;
    std::string name;
    std::string handle;
    std::string subscribers;
    std::string video_count;
    std::string avatar_url;
    std::string banner_url;
    std::string description;
    std::vector<ChannelTab> tabs;
};

struct PlaylistInfo {
    std::string id;
    std::string title;
    std::string owner;
    std::string meta;
    std::string description;
    std::string thumbnail_url;
};

struct HomeFeed {
    Kiosk kiosk;
    std::vector<StreamItem> items;
    std::optional<ChannelInfo> channel;
    std::optional<PlaylistInfo> playlist;
    std::string next_page_token;
    bool next_page_uses_search = false;
    bool next_page_allows_shorts = false;
};

struct SearchResults {
    std::string query;
    std::vector<StreamItem> items;
    bool used_fallback = false;
    std::string next_page_token;
};

struct StreamDetail {
    StreamItem item;
    std::string description;
    std::string channel_subscriber_count_text;
    std::string channel_avatar_url;
    std::vector<StreamItem> related_items;
    std::optional<std::string> playback_url;
};

struct CommentSort {
    std::string title;
    std::string token;
    bool selected = false;
};

struct CommentPage {
    std::string title;
    std::vector<CommentItem> items;
    std::string next_page_token;
    std::string count_text;
    std::vector<CommentSort> sorts;
};

struct NotificationItem {
    std::string text;
    std::string time;
    std::string avatar_url;
    std::string thumbnail_url;
    std::string video_id;
    bool unread = false;
};

struct YouTubeAccount {
    std::string name;
    std::string handle;
    std::string page_id;
    std::string photo_url;
    bool selected = false;
};

struct Chapter {
    double start = 0.0;
    std::string title;
};

}  // namespace newpipe
