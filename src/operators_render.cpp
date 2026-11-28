// Operator screen: one side's operators in a scrolling list grouped by faction on the left, the one being looked at
// on a studio turntable in the middle and its dossier on the right, with the button that makes it the player's
// operator for that side.
#include "operators.h"
#include "renderer.h"

#include <algorithm>
#include <cstring>

namespace us {

namespace {
D2D1_COLOR_F rgba(float r, float g, float b, float a = 1.0f) { return D2D1::ColorF(r, g, b, a); }
const D2D1_COLOR_F kWhite = rgba(0.90f, 0.91f, 0.92f);
const D2D1_COLOR_F kDim = rgba(0.66f, 0.68f, 0.70f);
const D2D1_COLOR_F kFaint = rgba(0.48f, 0.50f, 0.52f);
const D2D1_COLOR_F kAccent = rgba(0.88f, 0.56f, 0.16f);
const D2D1_COLOR_F kPanelBg = rgba(0.015f, 0.017f, 0.019f, 0.88f);
const D2D1_COLOR_F kTColor = rgba(0.86f, 0.64f, 0.26f);
const D2D1_COLOR_F kCTColor = rgba(0.40f, 0.58f, 0.86f);

struct OperatorLayout {
    float lx, ly, lw, lh; // left panel
    float listY, listH;   // the scrolling list inside it
    float rx, ry, rw, rh; // right panel: the dossier
};

OperatorLayout operatorLayout(float W, float H, float s) {
    OperatorLayout L;
    L.lx = 28 * s;
    L.ly = 28 * s;
    L.lw = 460 * s;
    L.lh = H - 56 * s;
    L.listY = L.ly + 192 * s;
    L.listH = std::max(60 * s, L.ly + L.lh - 84 * s - 14 * s - L.listY);
    L.rw = 500 * s;
    L.rx = W - L.rw - 28 * s;
    L.ry = 28 * s;
    L.rh = H - 56 * s;
    return L;
}
} // namespace

bool Renderer::overOperatorList(POINT p) const {
    return p.x >= opList_[0] && p.x <= opList_[0] + opList_[2] && p.y >= opList_[1] && p.y <= opList_[1] + opList_[3];
}

void Renderer::renderOperatorScene(const FrameParams& fp) {
    const OperatorScreen& os = *fp.operators;
    OperatorLayout L = operatorLayout(float(width_), float(height_), uiScale_);
    int slot = os.shownSlot();
    renderStudio(slot >= 0 ? slot : -1, os.yaw, os.zoom, (L.lx + L.lw + L.rx) * 0.5f, -1, fp);
    beginHud();
    drawOperatorUi(fp);
    endHud();
    captureIfRequested();
    presentFrame();
}

void Renderer::drawOperatorUi(const FrameParams& fp) {
    const OperatorScreen& os = *fp.operators;
    const POINT mouse = fp.mouse;
    const float W = float(width_), H = float(height_);
    const OperatorLayout L = operatorLayout(W, H, uiScale_);
    const bool isT = os.side == Team::T;
    const int s = sideIndex(os.side);
    const D2D1_COLOR_F teamColor = isT ? kTColor : kCTColor;
    const int count = operatorCount(os.side);
    const int equipped = os.choice ? os.choice->forSide(os.side) : 0;
    const int shown = std::clamp(os.shown, 0, count - 1);

    // The 3D view between the panels turns the operator when dragged (added first so panel controls win).
    clickTargets_.push_back({L.lx + L.lw, 0, L.rx - (L.lx + L.lw), H, {UiAction::OpPreview, 0}});
    clickTargets_.push_back({L.lx, L.ly, L.lw, L.lh, {UiAction::OpPanel, 0}});
    clickTargets_.push_back({L.rx, L.ry, L.rw, L.rh, {UiAction::OpPanel, 0}});

    // ---- Left: the side's operators ----
    fillRect(L.lx, L.ly, L.lw, L.lh, kPanelBg);
    float x = L.lx + sc(22), w = L.lw - sc(44), y = L.ly + sc(18);
    text("OPERATORS", x, y, w, sc(52), tfLarge_, kWhite);
    y += sc(52);
    char sub[96];
    std::snprintf(sub, sizeof(sub), "%d soldiers. Choose who you deploy as on %s.", count, isT ? "Team A" : "Team B");
    text(sub, x, y, w, sc(28), tfSmall_, kFaint);
    y += sc(44);
    float bw2 = (w - sc(10)) * 0.5f;
    button(x, y, bw2, sc(50), "TEAM A", {UiAction::OpSide, 0}, mouse, isT);
    button(x + bw2 + sc(10), y, bw2, sc(50), "TEAM B", {UiAction::OpSide, 1}, mouse, !isT);

    // The list scrolls inside its own window (wheel over it, or drag the bar).
    const float listX = L.lx + sc(12), listW = L.lw - sc(24);
    opList_[0] = listX;
    opList_[1] = L.listY;
    opList_[2] = listW;
    opList_[3] = L.listH;
    opListView_ = L.listH / uiScale_;
    const float contentH = operatorListHeight(os.side);
    const bool scrolls = contentH > opListView_ + 0.5f;
    const float rowX = listX + sc(10), rowW = listW - sc(scrolls ? 30.0f : 20.0f);
    d2dRt_->PushAxisAlignedClip(D2D1::RectF(listX, L.listY, listX + listW, L.listY + L.listH), D2D1_ANTIALIAS_MODE_ALIASED);
    const char* faction = nullptr;
    for (int i = 0; i < count; ++i) {
        const OperatorDef& def = operatorDef(os.side, i);
        float top = L.listY + sc(operatorRowTop(os.side, i) - os.scroll);
        if (!faction || std::strcmp(faction, def.faction) != 0) { // the faction's header above its first operator
            faction = def.faction;
            float hy = top - sc(kOpListHeader);
            if (hy + sc(kOpListHeader) >= L.listY && hy <= L.listY + L.listH) {
                text(def.faction, rowX + sc(2), hy + sc(8), rowW, sc(26), tfSmall_, teamColor);
                fillRect(rowX, hy + sc(kOpListHeader) - sc(6), rowW, sc(1.5f), rgba(teamColor.r, teamColor.g, teamColor.b, 0.35f));
            }
        }
        const float rowH = sc(kOpListRow);
        if (top + rowH < L.listY || top > L.listY + L.listH) continue;
        const bool sel = i == shown;
        const bool inList = mouse.y >= L.listY && mouse.y <= L.listY + L.listH;
        const bool hover = inList && mouse.x >= rowX && mouse.x <= rowX + rowW && mouse.y >= top && mouse.y <= top + rowH;
        const bool missing = os.slot[s][i] == OperatorScreen::kMissing;
        fillRect(rowX, top, rowW, rowH,
                 sel ? rgba(0.14f, 0.15f, 0.17f, 0.95f) : (hover ? rgba(0.11f, 0.12f, 0.14f, 0.94f) : rgba(0.065f, 0.072f, 0.082f, 0.88f)));
        if (sel) strokeRect(rowX, top, rowW, rowH, rgba(teamColor.r, teamColor.g, teamColor.b, 0.85f), 2.0f);
        if (i == equipped) fillRect(rowX, top, sc(6), rowH, teamColor);
        text(def.name, rowX + sc(18), top + sc(6), rowW - sc(140), sc(30), tfMed_, missing ? kFaint : kWhite);
        text(missing ? "model missing" : def.role, rowX + sc(18), top + sc(34), rowW - sc(30), sc(24), tfSmall_, kDim);
        if (i == equipped)
            text("EQUIPPED", rowX + rowW - sc(126), top + sc(8), sc(112), sc(26), tfSmall_, teamColor, DWRITE_TEXT_ALIGNMENT_TRAILING);
        // Only the part of the row inside the list window takes clicks.
        float cy0 = std::max(top, L.listY), cy1 = std::min(top + rowH, L.listY + L.listH);
        if (cy1 > cy0) clickTargets_.push_back({rowX, cy0, rowW, cy1 - cy0, {UiAction::OpShow, i}});
    }
    d2dRt_->PopAxisAlignedClip();
    if (scrolls) { // the bar: where the window is in the list
        float barX = listX + listW - sc(12), barW = sc(5);
        fillRect(barX, L.listY, barW, L.listH, rgba(1, 1, 1, 0.06f));
        float thumbH = std::max(sc(28), L.listH * opListView_ / contentH);
        float t = os.scroll / std::max(1.0f, contentH - opListView_);
        fillRect(barX, L.listY + (L.listH - thumbH) * std::clamp(t, 0.0f, 1.0f), barW, thumbH, rgba(1, 1, 1, 0.35f));
        // Fades at the ends hint at more rows beyond the window.
        if (os.scroll > 1.0f)
            for (int k = 0; k < 6; ++k) fillRect(listX, L.listY + sc(3.0f * k), listW - sc(14), sc(3), rgba(0.02f, 0.03f, 0.04f, 0.45f * (1.0f - k / 6.0f)));
        if (os.scroll < contentH - opListView_ - 1.0f)
            for (int k = 0; k < 6; ++k)
                fillRect(listX, L.listY + L.listH - sc(3.0f * (k + 1)), listW - sc(14), sc(3), rgba(0.02f, 0.03f, 0.04f, 0.45f * (1.0f - k / 6.0f)));
    }
    float by = L.ly + L.lh - sc(84);
    button(x, by, w, sc(64), "DONE", {UiAction::OpDone, 0}, mouse, true, true, tfLarge_);

    // ---- Right: dossier (+ modular gear customizer for modular operators) ----
    const OperatorDef& def = operatorDef(os.side, shown);
    fillRect(L.rx, L.ry, L.rw, L.rh, kPanelBg);
    float rx = L.rx + sc(26), rw = L.rw - sc(52), ry = L.ry + sc(24);
    std::string head = std::string(isT ? "TEAM A  \xC2\xB7  " : "TEAM B  \xC2\xB7  ") + def.faction;
    text(head, rx, ry, rw, sc(28), tfSmall_, teamColor);
    ry += sc(34);
    text(def.name, rx, ry, rw, sc(56), tfLarge_, kWhite);
    ry += sc(54);
    text(def.role, rx, ry, rw, sc(32), tfMed_, kAccent);
    ry += sc(40);
    fillRect(rx, ry, rw, sc(2), rgba(1, 1, 1, 0.12f));
    ry += sc(14);
    if (def.modular && os.choice) {
        const ModularLoadout& mod = os.choice->modularFor(os.side);
        text("CUSTOMIZE GEAR", rx, ry, rw, sc(24), tfSmall_, teamColor);
        ry += sc(28);
        const float rby = L.ry + L.rh - sc(150);
        const float availH = std::max(sc(220), rby - sc(52) - ry);
        const float rowStep = std::min(sc(40), availH / float(kModSlotCount));
        const float rowH = std::max(sc(24), rowStep - sc(5));
        const float btnW = sc(34);
        const float lblW = sc(124);
        for (int i = 0; i < kModSlotCount; ++i) {
            const ModSlot ms = static_cast<ModSlot>(i);
            text(modSlotLabel(ms), rx, ry, lblW, rowH, tfSmall_, kDim);
            const float bx0 = rx + lblW;
            const float valW = rw - lblW - btnW * 2.0f - sc(8);
            button(bx0, ry, btnW, rowH, "<", {UiAction::OpModCycle, i * 2}, mouse, false, true, tfSmall_);
            fillRect(bx0 + btnW + sc(4), ry, valW, rowH, rgba(0.11f, 0.13f, 0.16f, 0.90f));
            text(modOptionName(ms, mod.slot[i]), bx0 + btnW + sc(8), ry, valW - sc(8), rowH, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            button(bx0 + btnW + valW + sc(8), ry, btnW, rowH, ">", {UiAction::OpModCycle, i * 2 + 1}, mouse, false, true, tfSmall_);
            ry += rowStep;
        }
        ry += sc(6);
        const float hw = (rw - sc(10)) * 0.5f;
        button(rx, ry, hw, sc(34), "RANDOMIZE", {UiAction::OpModRandom, 0}, mouse, false, true, tfSmall_);
        button(rx + hw + sc(10), ry, hw, sc(34), "RESET DEFAULT", {UiAction::OpModReset, 0}, mouse, false, true, tfSmall_);
    } else {
        DWRITE_WORD_WRAPPING wrap = tfBody_->GetWordWrapping();
        tfBody_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        text(def.about, rx, ry, rw, sc(190), tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        tfBody_->SetWordWrapping(wrap);
    }

    float rby = L.ry + L.rh - sc(150);
    const bool isEquipped = shown == equipped;
    const int shownSlot = os.shownSlot();
    button(rx, rby, rw, sc(64), isEquipped ? "EQUIPPED" : "SELECT OPERATOR", {UiAction::OpEquip, 0},
           mouse, isEquipped, shownSlot >= 0 && !isEquipped, tfLarge_);
    text("Your squadmates wear the other soldiers on this side.", rx,
         rby + sc(78), rw, sc(28), tfSmall_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);

    // ---- The preview: loading / missing notes, view buttons and a hint ----
    float gx = L.lx + L.lw, gw = L.rx - gx;
    if (shownSlot == OperatorScreen::kNotLoaded)
        text("LOADING OPERATOR\xE2\x80\xA6", gx, H * 0.5f - sc(20), gw, sc(40), tfMed_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
    else if (shownSlot == OperatorScreen::kMissing)
        text("This operator's model did not load.", gx, H * 0.5f - sc(20), gw, sc(40), tfMed_, kFaint, DWRITE_TEXT_ALIGNMENT_CENTER);
    float vbw = sc(130);
    float vx = gx + gw * 0.5f - vbw - sc(5), vy = H - sc(96);
    button(vx, vy, vbw, sc(44), "WHOLE BODY", {UiAction::OpView, 0}, mouse, os.zoomTarget < 0.5f, true, tfBody_);
    button(vx + vbw + sc(10), vy, vbw, sc(44), "FACE", {UiAction::OpView, 1}, mouse, os.zoomTarget >= 0.5f, true, tfBody_);
    text("Drag to turn  \xC2\xB7  wheel to zoom  \xC2\xB7  up / down to browse", gx, vy + sc(50), gw, sc(28), tfSmall_, kFaint,
         DWRITE_TEXT_ALIGNMENT_CENTER);
}

} // namespace us
