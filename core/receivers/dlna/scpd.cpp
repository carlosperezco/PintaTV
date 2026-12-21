/**
 * @file scpd.cpp
 * @brief Generación de las descripciones de servicio UPnP AV.
 *
 * Referencias: UPnP AVTransport:1, RenderingControl:1 y ConnectionManager:1
 * Service Templates (UPnP Forum, 2002).
 */
#include "dlna/scpd.h"

#include <vector>

namespace vtv::dlna {

namespace {

struct Arg {
    const char* name;
    bool out;
    const char* var;
};
struct Action {
    const char* name;
    std::vector<Arg> args;
};
struct Var {
    const char* name;
    const char* type;
    bool evented;
    std::vector<const char*> allowed;
    const char* range = nullptr; ///< "mínimo,máximo,paso"
};

std::string build(const std::vector<Action>& actions, const std::vector<Var>& vars)
{
    std::string x;
    x.reserve(8192);
    x += "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
         "<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\">\n"
         "<specVersion><major>1</major><minor>0</minor></specVersion>\n<actionList>\n";
    for (const auto& a : actions) {
        x += "<action><name>";
        x += a.name;
        x += "</name>";
        if (!a.args.empty()) {
            x += "<argumentList>";
            for (const auto& g : a.args) {
                x += "<argument><name>";
                x += g.name;
                x += "</name><direction>";
                x += g.out ? "out" : "in";
                x += "</direction><relatedStateVariable>";
                x += g.var;
                x += "</relatedStateVariable></argument>";
            }
            x += "</argumentList>";
        }
        x += "</action>\n";
    }
    x += "</actionList>\n<serviceStateTable>\n";
    for (const auto& v : vars) {
        x += "<stateVariable sendEvents=\"";
        x += v.evented ? "yes" : "no";
        x += "\"><name>";
        x += v.name;
        x += "</name><dataType>";
        x += v.type;
        x += "</dataType>";
        if (!v.allowed.empty()) {
            x += "<allowedValueList>";
            for (const char* a : v.allowed) {
                x += "<allowedValue>";
                x += a;
                x += "</allowedValue>";
            }
            x += "</allowedValueList>";
        }
        if (v.range) {
            const std::string r = v.range;
            const size_t c1 = r.find(','), c2 = r.find(',', c1 + 1);
            x += "<allowedValueRange><minimum>" + r.substr(0, c1) + "</minimum><maximum>" +
                 r.substr(c1 + 1, c2 - c1 - 1) + "</maximum><step>" + r.substr(c2 + 1) + "</step></allowedValueRange>";
        }
        x += "</stateVariable>\n";
    }
    x += "</serviceStateTable>\n</scpd>\n";
    return x;
}

const Arg kInstance{"InstanceID", false, "A_ARG_TYPE_InstanceID"};

} // namespace

std::string scpdAVTransport()
{
    const std::vector<Action> actions = {
        {"SetAVTransportURI", {kInstance, {"CurrentURI", false, "AVTransportURI"},
                               {"CurrentURIMetaData", false, "AVTransportURIMetaData"}}},
        {"SetNextAVTransportURI", {kInstance, {"NextURI", false, "NextAVTransportURI"},
                                   {"NextURIMetaData", false, "NextAVTransportURIMetaData"}}},
        {"GetMediaInfo", {kInstance,
                          {"NrTracks", true, "NumberOfTracks"},
                          {"MediaDuration", true, "CurrentMediaDuration"},
                          {"CurrentURI", true, "AVTransportURI"},
                          {"CurrentURIMetaData", true, "AVTransportURIMetaData"},
                          {"NextURI", true, "NextAVTransportURI"},
                          {"NextURIMetaData", true, "NextAVTransportURIMetaData"},
                          {"PlayMedium", true, "PlaybackStorageMedium"},
                          {"RecordMedium", true, "RecordStorageMedium"},
                          {"WriteStatus", true, "RecordMediumWriteStatus"}}},
        {"GetTransportInfo", {kInstance,
                              {"CurrentTransportState", true, "TransportState"},
                              {"CurrentTransportStatus", true, "TransportStatus"},
                              {"CurrentSpeed", true, "TransportPlaySpeed"}}},
        {"GetPositionInfo", {kInstance,
                             {"Track", true, "CurrentTrack"},
                             {"TrackDuration", true, "CurrentTrackDuration"},
                             {"TrackMetaData", true, "CurrentTrackMetaData"},
                             {"TrackURI", true, "CurrentTrackURI"},
                             {"RelTime", true, "RelativeTimePosition"},
                             {"AbsTime", true, "AbsoluteTimePosition"},
                             {"RelCount", true, "RelativeCounterPosition"},
                             {"AbsCount", true, "AbsoluteCounterPosition"}}},
        {"GetDeviceCapabilities", {kInstance,
                                   {"PlayMedia", true, "PossiblePlaybackStorageMedia"},
                                   {"RecMedia", true, "PossibleRecordStorageMedia"},
                                   {"RecQualityModes", true, "PossibleRecordQualityModes"}}},
        {"GetTransportSettings", {kInstance,
                                  {"PlayMode", true, "CurrentPlayMode"},
                                  {"RecQualityMode", true, "CurrentRecordQualityMode"}}},
        {"Stop", {kInstance}},
        {"Play", {kInstance, {"Speed", false, "TransportPlaySpeed"}}},
        {"Pause", {kInstance}},
        {"Seek", {kInstance, {"Unit", false, "A_ARG_TYPE_SeekMode"}, {"Target", false, "A_ARG_TYPE_SeekTarget"}}},
        {"Next", {kInstance}},
        {"Previous", {kInstance}},
        {"GetCurrentTransportActions", {kInstance, {"Actions", true, "CurrentTransportActions"}}},
    };
    const std::vector<Var> vars = {
        {"TransportState", "string", false, {"STOPPED", "PLAYING", "PAUSED_PLAYBACK", "TRANSITIONING", "NO_MEDIA_PRESENT"}},
        {"TransportStatus", "string", false, {"OK", "ERROR_OCCURRED"}},
        {"PlaybackStorageMedium", "string", false, {"NONE", "NETWORK", "UNKNOWN"}},
        {"RecordStorageMedium", "string", false, {"NOT_IMPLEMENTED"}},
        {"PossiblePlaybackStorageMedia", "string", false, {}},
        {"PossibleRecordStorageMedia", "string", false, {}},
        {"CurrentPlayMode", "string", false, {"NORMAL"}},
        {"TransportPlaySpeed", "string", false, {"1"}},
        {"RecordMediumWriteStatus", "string", false, {"NOT_IMPLEMENTED"}},
        {"CurrentRecordQualityMode", "string", false, {"NOT_IMPLEMENTED"}},
        {"PossibleRecordQualityModes", "string", false, {}},
        {"NumberOfTracks", "ui4", false, {}, "0,1,1"},
        {"CurrentTrack", "ui4", false, {}, "0,1,1"},
        {"CurrentTrackDuration", "string", false, {}},
        {"CurrentMediaDuration", "string", false, {}},
        {"CurrentTrackMetaData", "string", false, {}},
        {"CurrentTrackURI", "string", false, {}},
        {"AVTransportURI", "string", false, {}},
        {"AVTransportURIMetaData", "string", false, {}},
        {"NextAVTransportURI", "string", false, {}},
        {"NextAVTransportURIMetaData", "string", false, {}},
        {"RelativeTimePosition", "string", false, {}},
        {"AbsoluteTimePosition", "string", false, {}},
        {"RelativeCounterPosition", "i4", false, {}},
        {"AbsoluteCounterPosition", "i4", false, {}},
        {"CurrentTransportActions", "string", false, {}},
        {"LastChange", "string", true, {}},
        {"A_ARG_TYPE_SeekMode", "string", false, {"REL_TIME", "ABS_TIME", "TRACK_NR"}},
        {"A_ARG_TYPE_SeekTarget", "string", false, {}},
        {"A_ARG_TYPE_InstanceID", "ui4", false, {}},
    };
    return build(actions, vars);
}

std::string scpdRenderingControl()
{
    const Arg channel{"Channel", false, "A_ARG_TYPE_Channel"};
    const std::vector<Action> actions = {
        {"ListPresets", {kInstance, {"CurrentPresetNameList", true, "PresetNameList"}}},
        {"SelectPreset", {kInstance, {"PresetName", false, "A_ARG_TYPE_PresetName"}}},
        {"GetMute", {kInstance, channel, {"CurrentMute", true, "Mute"}}},
        {"SetMute", {kInstance, channel, {"DesiredMute", false, "Mute"}}},
        {"GetVolume", {kInstance, channel, {"CurrentVolume", true, "Volume"}}},
        {"SetVolume", {kInstance, channel, {"DesiredVolume", false, "Volume"}}},
    };
    const std::vector<Var> vars = {
        {"PresetNameList", "string", false, {}},
        {"LastChange", "string", true, {}},
        {"Mute", "boolean", false, {}},
        {"Volume", "ui2", false, {}, "0,100,1"},
        {"A_ARG_TYPE_Channel", "string", false, {"Master"}},
        {"A_ARG_TYPE_InstanceID", "ui4", false, {}},
        {"A_ARG_TYPE_PresetName", "string", false, {"FactoryDefaults"}},
    };
    return build(actions, vars);
}

std::string scpdConnectionManager()
{
    const std::vector<Action> actions = {
        {"GetProtocolInfo", {{"Source", true, "SourceProtocolInfo"}, {"Sink", true, "SinkProtocolInfo"}}},
        {"GetCurrentConnectionIDs", {{"ConnectionIDs", true, "CurrentConnectionIDs"}}},
        {"GetCurrentConnectionInfo", {{"ConnectionID", false, "A_ARG_TYPE_ConnectionID"},
                                      {"RcsID", true, "A_ARG_TYPE_RcsID"},
                                      {"AVTransportID", true, "A_ARG_TYPE_AVTransportID"},
                                      {"ProtocolInfo", true, "A_ARG_TYPE_ProtocolInfo"},
                                      {"PeerConnectionManager", true, "A_ARG_TYPE_ConnectionManager"},
                                      {"PeerConnectionID", true, "A_ARG_TYPE_ConnectionID"},
                                      {"Direction", true, "A_ARG_TYPE_Direction"},
                                      {"Status", true, "A_ARG_TYPE_ConnectionStatus"}}},
    };
    const std::vector<Var> vars = {
        {"SourceProtocolInfo", "string", true, {}},
        {"SinkProtocolInfo", "string", true, {}},
        {"CurrentConnectionIDs", "string", true, {}},
        {"A_ARG_TYPE_ConnectionStatus", "string", false,
         {"OK", "ContentFormatMismatch", "InsufficientBandwidth", "UnreliableChannel", "Unknown"}},
        {"A_ARG_TYPE_ConnectionManager", "string", false, {}},
        {"A_ARG_TYPE_Direction", "string", false, {"Input", "Output"}},
        {"A_ARG_TYPE_ProtocolInfo", "string", false, {}},
        {"A_ARG_TYPE_ConnectionID", "i4", false, {}},
        {"A_ARG_TYPE_AVTransportID", "i4", false, {}},
        {"A_ARG_TYPE_RcsID", "i4", false, {}},
    };
    return build(actions, vars);
}

std::string sinkProtocolInfo()
{
    // mpv/FFmpeg reproduce casi cualquier formato; se declaran los habituales para
    // que los controladores que filtran por tipo MIME acepten enviar el contenido.
    static const char* const mimes[] = {
        // Vídeo
        "video/mp4", "video/x-matroska", "video/webm", "video/mpeg", "video/mp2t", "video/vnd.dlna.mpeg-tts",
        "video/quicktime", "video/x-msvideo", "video/avi", "video/x-ms-wmv", "video/x-flv", "video/3gpp",
        "video/x-m4v", "video/ogg", "application/vnd.apple.mpegurl", "application/x-mpegURL",
        "application/dash+xml", "application/ogg",
        // Audio
        "audio/mpeg", "audio/mp4", "audio/x-m4a", "audio/aac", "audio/vnd.dlna.adts", "audio/flac", "audio/x-flac",
        "audio/wav", "audio/x-wav", "audio/L16", "audio/ogg", "audio/opus", "audio/webm", "audio/x-ms-wma",
        // Imagen
        "image/jpeg", "image/png", "image/gif", "image/bmp", "image/webp",
    };
    std::string r;
    for (const char* m : mimes) {
        if (!r.empty()) r += ',';
        r += "http-get:*:";
        r += m;
        r += ":*";
    }
    return r;
}

} // namespace vtv::dlna
