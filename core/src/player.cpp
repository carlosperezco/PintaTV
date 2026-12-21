/**
 * @file player.cpp
 * @brief Funciones auxiliares de player.h.
 */
#include "vtvcore/player.h"
#include "vtvcore/util.h"

namespace vtv {

const char* toString(PlayState s)
{
    switch (s) {
    case PlayState::Idle: return "idle";
    case PlayState::Loading: return "loading";
    case PlayState::Playing: return "playing";
    case PlayState::Paused: return "paused";
    case PlayState::Stopped: return "stopped";
    case PlayState::Ended: return "ended";
    case PlayState::Error: return "error";
    }
    return "idle";
}

const char* toString(TrackInfo::Type t) { return t == TrackInfo::Type::Audio ? "audio" : "subtitle"; }

std::string trackLabel(const TrackInfo& t)
{
    std::string r = t.title;
    if (!t.lang.empty()) r += r.empty() ? t.lang : " (" + t.lang + ")";
    if (r.empty()) r = "#" + std::to_string(t.id);
    if (!t.codec.empty()) r += " · " + t.codec;
    if (t.external) r += " · ext";
    return r;
}

MediaKind kindFromMime(std::string_view mime)
{
    if (util::istartsWith(mime, "video/")) return MediaKind::Video;
    if (util::istartsWith(mime, "audio/")) return MediaKind::Audio;
    if (util::istartsWith(mime, "image/")) return MediaKind::Image;
    // Listas HLS/DASH: casi siempre vídeo.
    if (util::iequals(mime, "application/vnd.apple.mpegurl") || util::iequals(mime, "application/x-mpegurl") ||
        util::iequals(mime, "application/dash+xml"))
        return MediaKind::Video;
    return MediaKind::Unknown;
}

MediaKind kindFromUpnpClass(std::string_view c)
{
    if (util::istartsWith(c, "object.item.videoItem")) return MediaKind::Video;
    if (util::istartsWith(c, "object.item.audioItem")) return MediaKind::Audio;
    if (util::istartsWith(c, "object.item.imageItem")) return MediaKind::Image;
    return MediaKind::Unknown;
}

} // namespace vtv
