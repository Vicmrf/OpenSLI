#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>

namespace opensli {

enum class ColorSpace { Srgb8, Hdr10 };
enum class PresentMode { Fifo, Mailbox };
enum class PresentOwner { Secondary, Primary, Offscreen };
enum class LinkNote { Unknown, Internal, Usb4, OcuLink };

struct FrameMetadata {
    uint64_t frame_id = 0;
    int epoch = 0;
    uint64_t monotonic_ns = 0;
    ColorSpace color = ColorSpace::Srgb8;
    int crop_x = 0;
    int crop_y = 0;
    int crop_w = 0;
    int crop_h = 0;
    uint64_t fence = 0;
    bool depth = false;
    bool motion = false;
    bool hud = false;
    bool reset = false;
    bool generated = false;
    int width = 0;
    int height = 0;
};

struct SurfaceCaps {
    bool hdr10 = false;
    bool mailbox = false;
    int width = 0;
    int height = 0;
};

struct PresentDecision {
    ColorSpace color = ColorSpace::Srgb8;
    PresentMode mode = PresentMode::Fifo;
    bool reset_epoch = false;
};

// Secondary presents when it can. Otherwise the primary. Otherwise stay offscreen.
inline PresentOwner choose_owner(bool secondary_can_present, bool primary_can_present) {
    if (secondary_can_present) return PresentOwner::Secondary;
    if (primary_can_present) return PresentOwner::Primary;
    return PresentOwner::Offscreen;
}

// HDR and mailbox are selected only when the surface reports them.
// A size change requests an epoch reset so old fences cannot be presented.
inline PresentDecision decide_present(const SurfaceCaps& now, const SurfaceCaps* previous) {
    if (now.width <= 0 || now.height <= 0) throw std::invalid_argument("invalid surface");
    PresentDecision decision;
    decision.color = now.hdr10 ? ColorSpace::Hdr10 : ColorSpace::Srgb8;
    decision.mode = now.mailbox ? PresentMode::Mailbox : PresentMode::Fifo;
    if (previous && (previous->width != now.width || previous->height != now.height ||
                     previous->hdr10 != now.hdr10 || previous->mailbox != now.mailbox)) decision.reset_epoch = true;
    return decision;
}

// The program cannot detect the cable. This parses an operator annotation only.
inline LinkNote parse_link_note(const std::string& text) {
    if (text.empty() || text == "unknown") return LinkNote::Unknown;
    if (text == "internal") return LinkNote::Internal;
    if (text == "usb4") return LinkNote::Usb4;
    if (text == "oculink") return LinkNote::OcuLink;
    throw std::invalid_argument("link note must be unknown, internal, usb4 or oculink");
}

inline const char* link_note_label(LinkNote note) {
    switch (note) {
    case LinkNote::Internal: return "internal (operator-supplied, not detected)";
    case LinkNote::Usb4: return "usb4 (operator-supplied, not detected)";
    case LinkNote::OcuLink: return "oculink (operator-supplied, not detected)";
    case LinkNote::Unknown: break;
    }
    return "unknown (cable not detected)";
}

inline const char* color_label(ColorSpace color) {
    return color == ColorSpace::Hdr10 ? "hdr10" : "srgb8";
}

inline const char* present_mode_label(PresentMode mode) {
    return mode == PresentMode::Mailbox ? "mailbox" : "fifo";
}

}  // namespace opensli
