#include "operators.h"
#include "skins.h"
#include "renderer.h"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdio>

namespace us {

namespace {

D2D1_COLOR_F rgba(float r, float g, float b, float a = 1.0f) { return D2D1::ColorF(r, g, b, a); }

const D2D1_COLOR_F kWhite = rgba(1, 1, 1);
const D2D1_COLOR_F kDim = rgba(0.75f, 0.75f, 0.75f);
const D2D1_COLOR_F kPanel = rgba(0.04f, 0.05f, 0.06f, 0.62f);
const D2D1_COLOR_F kPanelSolid = rgba(0.07f, 0.08f, 0.10f, 0.94f);
const D2D1_COLOR_F kTColor = rgba(0.92f, 0.70f, 0.30f);
const D2D1_COLOR_F kCTColor = rgba(0.42f, 0.62f, 0.95f);
const D2D1_COLOR_F kGreen = rgba(0.45f, 0.85f, 0.35f);
const D2D1_COLOR_F kRed = rgba(0.92f, 0.25f, 0.20f);
const D2D1_COLOR_F kAccent = rgba(0.95f, 0.62f, 0.15f);

const D2D1_COLOR_F kAmber = rgba(0.98f, 0.64f, 0.16f);
const D2D1_COLOR_F kCyan = rgba(0.30f, 0.82f, 1.0f);
const D2D1_COLOR_F kEdge = rgba(1, 1, 1, 0.10f);
const D2D1_COLOR_F kFaintHud = rgba(0.55f, 0.58f, 0.62f);
D2D1_COLOR_F teamColor(Team t) {
    if (gStrikeTeamNames) return t == Team::T ? kAmber : kCyan; // Vectorpoint / Humanoids, as on the menu
    return isTeamA(t) ? kTColor : kCTColor; // (a team keeps its colour when the bomb's sides swap)
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string fmtTime(float seconds) {
    int s = static_cast<int>(std::ceil(std::max(0.0f, seconds)));
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d:%02d", s / 60, s % 60);
    return buf;
}

struct AiIntentTag {
    const char* shortLbl;
    D2D1_COLOR_F col;
};

AiIntentTag classifyBotIntent(const GameState& s, const Player& p, std::string* detailOut = nullptr) {
    if (!p.alive) {
        if (detailOut) *detailOut = p.outOfLives ? "ELIMINATED (NO LIVES)" : "RESPAWNING...";
        return {"DOWN", rgba(0.55f, 0.58f, 0.62f, 0.80f)};
    }
    const BotBrain& b = p.bot;
    const size_t remPts = b.path.size() > b.pathIdx ? (b.path.size() - b.pathIdx) : 0;
    char dBuf[160] = {};
    if (b.stuckTimer > 1.2f) {
        std::snprintf(dBuf, sizeof(dBuf), "STUCK %.1fs  \xC2\xB7  Path %zu pts  \xC2\xB7  Goal (%.0f, %.0f)",
                      b.stuckTimer, remPts, b.goal.x, b.goal.z);
        if (detailOut) *detailOut = dBuf;
        return {"STUCK!", rgba(1.0f, 0.24f, 0.20f, 1.0f)};
    }
    if (s.bomb.state == BombState::Carried && s.bomb.carrierId == p.id && s.bomb.plantProgress > 0.0f) {
        if (detailOut) *detailOut = "PLANTING C4 AT BOMB SITE";
        return {"PLANTING", kAmber};
    }
    if (s.bomb.state == BombState::Planted && s.bomb.defuserId == p.id && s.bomb.defuseProgress > 0.0f) {
        if (detailOut) *detailOut = "DEFUSING C4";
        return {"DEFUSING", kCyan};
    }
    if (p.reloadLeft > 0.05f) {
        std::snprintf(dBuf, sizeof(dBuf), "RELOADING (%.1fs)  \xC2\xB7  %s", p.reloadLeft, b.coverTimer > 0.0f ? "In Cover" : "Exposed");
        if (detailOut) *detailOut = dBuf;
        return {"RELOAD", kAmber};
    }
    if (b.coverTimer > 0.0f) {
        std::snprintf(dBuf, sizeof(dBuf), "TAKING COVER (%.1fs)  \xC2\xB7  Path %zu pts", b.coverTimer, remPts);
        if (detailOut) *detailOut = dBuf;
        return {"COVER", rgba(0.36f, 0.90f, 1.0f, 0.96f)};
    }
    if (b.targetId >= 0 && b.seeTime > 0.04f) {
        const Player* tgt = findPlayer(s, b.targetId);
        std::snprintf(dBuf, sizeof(dBuf), "ENGAGING %s (%.0fm)  \xC2\xB7  %s",
                      tgt ? tgt->name.c_str() : "Enemy", b.targetDist < 999.0f ? b.targetDist : 0.0f,
                      p.scopeLevel > 0 ? "ADS" : "Hip/Burst");
        if (detailOut) *detailOut = dBuf;
        return {"ENGAGING", rgba(1.0f, 0.42f, 0.18f, 1.0f)};
    }
    if (b.flankTarget >= 0) {
        std::snprintf(dBuf, sizeof(dBuf), "FLANKING TARGET  \xC2\xB7  Path %zu pts", remPts);
        if (detailOut) *detailOut = dBuf;
        return {"FLANKING", rgba(0.86f, 0.56f, 1.0f, 0.96f)};
    }
    if (b.evadeTimer > 0.0f) {
        if (detailOut) *detailOut = "EVADING OBSTACLE / UNSTICK";
        return {"EVADING", rgba(1.0f, 0.82f, 0.24f, 0.95f)};
    }
    if (b.threatTimer > 0.5f) {
        std::snprintf(dBuf, sizeof(dBuf), "HUNTING LAST CONTACT  \xC2\xB7  Path %zu pts", remPts);
        if (detailOut) *detailOut = dBuf;
        return {"HUNTING", rgba(0.98f, 0.68f, 0.22f, 0.95f)};
    }
    if (remPts > 0) {
        std::snprintf(dBuf, sizeof(dBuf), "NAVIGATING  \xC2\xB7  Path %zu pts  \xC2\xB7  Goal (%.0f, %.0f)", remPts, b.goal.x, b.goal.z);
        if (detailOut) *detailOut = dBuf;
        return {"MOVING", rgba(0.82f, 0.88f, 0.94f, 0.90f)};
    }
    if (detailOut) *detailOut = "HOLDING ANGLE / PATROL";
    return {"HOLDING", rgba(0.62f, 0.70f, 0.78f, 0.85f)};
}

std::string money(int v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "$%d", v);
    return buf;
}

bool ownsWeapon(const Player& p, WeaponId w) {
    if (p.primary == w || p.secondary == w) return true;
    for (WeaponId g : p.grenades) {
        if (g == w) return true;
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Primitives
// ---------------------------------------------------------------------------------------------

void Renderer::beginHud() {
    d2dRt_->BeginDraw();
    d2dRt_->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Renderer::endHud() { d2dRt_->EndDraw(); }

void Renderer::fillRect(float x, float y, float w, float h, D2D1_COLOR_F c) {
    brush_->SetColor(c);
    d2dRt_->FillRectangle(D2D1::RectF(x, y, x + w, y + h), brush_);
}

void Renderer::strokeRect(float x, float y, float w, float h, D2D1_COLOR_F c, float width) {
    brush_->SetColor(c);
    d2dRt_->DrawRectangle(D2D1::RectF(x, y, x + w, y + h), brush_, width);
}

void Renderer::fillCircle(float x, float y, float r, D2D1_COLOR_F c) {
    brush_->SetColor(c);
    d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), brush_);
}

void Renderer::line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float width) {
    brush_->SetColor(c);
    d2dRt_->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush_, width);
}

void Renderer::text(const std::string& s, float x, float y, float w, float h, IDWriteTextFormat* fmt, D2D1_COLOR_F c,
                    DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT valign) {
    if (!fmt || s.empty()) return;
    std::wstring ws = widen(s);
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(valign);
    brush_->SetColor(c);
    d2dRt_->DrawText(ws.c_str(), static_cast<UINT32>(ws.size()), fmt, D2D1::RectF(x, y, x + w, y + h), brush_);
}

void Renderer::textS(const std::string& s, float x, float y, float w, float h, IDWriteTextFormat* fmt, D2D1_COLOR_F c,
                     DWRITE_TEXT_ALIGNMENT align) {
    float o = std::max(1.0f, sc(1.5f));
    text(s, x + o, y + o, w, h, fmt, rgba(0, 0, 0, 0.75f * c.a), align);
    text(s, x, y, w, h, fmt, c, align);
}

float Renderer::textWidth(const std::string& s, IDWriteTextFormat* fmt) {
    if (!fmt || s.empty()) return 0.0f;
    std::wstring ws = widen(s);
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwFactory_->CreateTextLayout(ws.c_str(), static_cast<UINT32>(ws.size()), fmt, 4000.0f, 400.0f, &layout))) return 0.0f;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    layout->Release();
    return m.widthIncludingTrailingWhitespace;
}

bool Renderer::button(float x, float y, float w, float h, const char* label, UiAction action, POINT mouse, bool selected,
                      bool enabled, IDWriteTextFormat* fmt) {
    bool hover = enabled && mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + h;
    D2D1_COLOR_F bg = selected ? rgba(0.85f, 0.52f, 0.12f, 0.92f) : rgba(0.16f, 0.18f, 0.21f, 0.88f);
    if (hover) bg = selected ? rgba(0.95f, 0.62f, 0.2f, 0.95f) : rgba(0.27f, 0.30f, 0.34f, 0.95f);
    if (!enabled) bg = rgba(0.10f, 0.10f, 0.11f, 0.8f);
    fillRect(x, y, w, h, bg);
    strokeRect(x, y, w, h, hover ? rgba(1, 1, 1, 0.6f) : rgba(1, 1, 1, 0.15f), 1.0f);
    text(label, x, y, w, h, fmt ? fmt : tfMed_, enabled ? kWhite : rgba(0.45f, 0.45f, 0.45f), DWRITE_TEXT_ALIGNMENT_CENTER);
    if (enabled) clickTargets_.push_back({x, y, w, h, action});
    return hover;
}

// ---------------------------------------------------------------------------------------------
// HUD composition
// ---------------------------------------------------------------------------------------------

void Renderer::drawHud(const FrameParams& fp, const Player* viewer, const Player* local) {
    const float W = float(width_), H = float(height_);
    activeBinds_ = fp.settings ? &fp.settings->binds : nullptr;
    gamepadActive_ = fp.gamepadActive;
    gamepadConnected_ = fp.gamepadConnected;
    if (fp.mode == ScreenMode::MainMenu || !fp.state) {
        drawMainMenu(fp);
        return;
    }
    const GameState& s = *fp.state;
    const Player* hudPlayer = viewer ? viewer : (local && local->alive ? local : nullptr);

    if (viewer) {
        // Inside a smoke cloud
        float smokeAlpha = 0.0f;
        for (const auto& sm : s.smokes) {
            float d = length(camPos_ - sm.center) / sm.radius;
            float grow = clampf((sm.maxTtl - sm.ttl) / 1.3f, 0.0f, 1.0f) * clampf(sm.ttl / 2.0f, 0.0f, 1.0f);
            if (d < 1.0f) smokeAlpha = std::max(smokeAlpha, clampf((1.0f - d) * 1.6f, 0.0f, 0.97f) * grow);
        }
        if (smokeAlpha > 0.0f) fillRect(0, 0, W, H, rgba(0.70f, 0.70f, 0.68f, smokeAlpha));

        // Compact overhead "TEAMMATE" (cyan) and "ENEMY" (red, strict unobstructed LOS & clear of smoke) labels.
        const bool showTeammates = fp.settings ? fp.settings->teammateLabels : true;
        const bool showEnemies = fp.settings ? fp.settings->enemyLabels : true;
        if ((showTeammates || showEnemies) && s.phase != Phase::MatchOver && !fp.buyOpen) {
            const GameMap& map = getGameMap();
            static const std::vector<PlayerHitbox> kNoPlayers;
            const Team myTeam = viewer->team;

            for (const Player& tp : s.players) {
                if (!tp.alive || tp.id == viewer->id) continue;
                const bool isTeammate = (tp.team == myTeam);
                if (isTeammate && !showTeammates) continue;
                if (!isTeammate && !showEnemies) continue;

                const Vec3 tPos = tp.prevPos + (tp.pos - tp.prevPos) * fp.interp;
                const float hullH = tp.dog ? StrikeConfig::kDogHeight
                                           : lerpf(lerpf(MatchConfig::kStandHeight, MatchConfig::kCrouchHeight, tp.duck),
                                                   MatchConfig::kProneHeight, tp.prone);
                const Vec3 chest = tPos + Vec3{0.0f, hullH * 0.65f, 0.0f};
                const Vec3 head = tPos + Vec3{0.0f, hullH * 0.92f, 0.0f};
                const float dist = length(head - camPos_);
                const float maxVisDist = isTeammate ? 85.0f : 72.0f;
                if (dist < 0.4f || dist > maxVisDist) continue;

                auto segClear = [&](const Vec3& target) -> bool {
                    const Vec3 d = target - camPos_;
                    const float len = length(d);
                    if (len < 0.05f) return true;
                    const Vec3 dir = d * (1.0f / len);
                    const RayHit rh = raycastWorld(map, camPos_, dir, len, kNoPlayers, -1, nullptr, true, true);
                    return !(rh.hit && rh.t < len - 0.18f);
                };
                bool visible = false;
                if (isTeammate) {
                    visible = segClear(head) || segClear(chest);
                    if (!visible && dist > 45.0f) continue;
                } else {
                    // Enemies: strictly visible line-of-sight only (never through walls or smoke clouds).
                    auto enemyClear = [&](const Vec3& target) -> bool {
                        return segClear(target) && !sightBlockedBySmoke(camPos_, target, s.smokes);
                    };
                    visible = enemyClear(head) || enemyClear(chest);
                    if (!visible) continue;
                }

                float sx, sy;
                const Vec3 labelWorld = tPos + Vec3{0.0f, hullH + (isTeammate ? 0.16f : 0.12f), 0.0f};
                if (!worldToScreen(labelWorld, sx, sy) || sx < sc(20) || sy < sc(20) || sx > W - sc(20) || sy > H - sc(20)) continue;

                const float distFade = clampf((maxVisDist - dist) / 18.0f, 0.28f, 1.0f);
                const float coverFade = visible ? 1.0f : 0.46f;
                const float smokeFade = isTeammate ? (1.0f - smokeAlpha * 0.75f) : clampf(1.0f - smokeAlpha * 1.45f, 0.0f, 1.0f);
                const float fade = distFade * coverFade * smokeFade;
                if (fade <= 0.03f) continue;

                const char* tag = isTeammate ? "TEAMMATE" : (s.firingRange ? tp.name.c_str() : "ENEMY");
                const D2D1_COLOR_F colText = isTeammate ? rgba(0.36f, 0.90f, 1.0f, 0.96f * fade)
                                                        : rgba(1.0f, 0.34f, 0.30f, 0.98f * fade);
                const D2D1_COLOR_F colBar = isTeammate ? rgba(0.28f, 0.86f, 1.0f, 0.92f * fade)
                                                       : rgba(1.0f, 0.26f, 0.22f, 0.94f * fade);
                const float tw = textWidth(tag, tfTiny_);
                const float pw = tw + sc(8), ph = sc(13);
                const float bx = sx - pw * 0.5f;
                const float by = sy - ph - sc(4);
                fillRound(bx, by, pw, ph, sc(3), rgba(0.02f, 0.03f, 0.05f, 0.52f * fade));
                textS(tag, bx, by, pw, ph, tfTiny_, colText, DWRITE_TEXT_ALIGNMENT_CENTER);
                float cvY = by + ph + sc(1.5f);
                if (tp.health < 99.5f) {
                    const float hpFrac = clampf(tp.health / 100.0f, 0.0f, 1.0f);
                    const float hbW = isTeammate ? sc(28) : sc(26), hbX = sx - hbW * 0.5f, hbY = by + ph + sc(1.5f);
                    fillRect(hbX, hbY, hbW, sc(2.0f), rgba(0.0f, 0.0f, 0.0f, 0.55f * fade));
                    if (hpFrac > 0.0f) fillRect(hbX, hbY, hbW * hpFrac, sc(2.0f), colBar);
                    cvY = hbY + sc(3.5f);
                }
                const float cvSz = isTeammate ? sc(2.8f) : sc(2.6f);
                line(sx - cvSz, cvY, sx, cvY + cvSz, colText, sc(1.3f));
                line(sx + cvSz, cvY, sx, cvY + cvSz, colText, sc(1.3f));
            }
        }

        const bool useRedDot = gunUsesRedDot(viewer->activeWeapon());
        bool canScope = getWeaponSpec(viewer->activeWeapon()).hasScope;
        float scopeIn = canScope ? scopeBlend_ : 0.0f;
        if (scopeIn > 0.42f) {
            float t = clampf((scopeIn - 0.42f) / 0.30f, 0.0f, 1.0f);
            drawScopeOverlay(t * t * (3.0f - 2.0f * t), useRedDot);
        }
        // Rifle scope: the sight picture takes over as the eyepiece reaches the eye. The ACOG keeps its housing in view
        // round the eyepiece and adds its reticle.
        if (holoPx_[2] > 0.01f) drawHoloReticle(useRedDot);
        if (acogAim(viewer->activeWeapon(), viewer->team)) {
            if (lensOn_) drawAcogOverlay(lensBlur_, useRedDot);
        } else if (hasRedDot(getWeaponSpec(viewer->activeWeapon())) && !ironSightAim(viewer->activeWeapon(), viewer->team) &&
                   scopeBlend_ > 0.62f) {
            float t = clampf((scopeBlend_ - 0.62f) / 0.22f, 0.0f, 1.0f);
            drawRedDotScopeOverlay(t * t * (3.0f - 2.0f * t), useRedDot);
        }
        // Damage vignette + low-health adrenaline heartbeat pulse (< 35 HP).
        float lowPulse = 0.0f;
        if (viewer->health < 35.0f) {
            float sev = clampf((35.0f - viewer->health) / 30.0f, 0.0f, 1.0f);
            float beat = 0.55f + 0.45f * std::pow(std::max(0.0f, std::sin(fp.time * 4.2f)), 3.0f);
            lowPulse = sev * 0.52f * beat;
        }
        float vigOp = std::min(1.0f, std::max(hurtFlash_, lowPulse));
        if (vigOp > 0.005f && vignette_) {
            vignette_->SetOpacity(vigOp);
            d2dRt_->FillRectangle(D2D1::RectF(0, 0, W, H), vignette_);
        }
        // Aiming through a red dot, the dot itself is the crosshair.
        bool redDotAim = hasRedDot(getWeaponSpec(viewer->activeWeapon())) && scopeBlend_ > 0.35f;
        if (scopeIn < 0.18f && !redDotAim && !fp.buyOpen)
            drawCrosshair(*viewer, fp.settings && fp.settings->followRecoilCrosshair);
        if (!fp.buyOpen) {
            drawHitMarker(*viewer);
            drawDamageIndicators(*viewer);
        }
    }
    if (!fp.buyOpen && s.phase != Phase::MatchOver) {
        drawKillToast();
        drawMedalRibbon();
    }

    // Cinematic True POV Replay Killcam / Final Killcam overlay with live slow-mo timeline & killer dossier!
    if (s.killcam.active && s.phase != Phase::MatchOver) {
        const KillcamReplay& kc = s.killcam;
        const float barH = H * 0.068f;
        fillRect(0.0f, 0.0f, W, barH, rgba(0.01f, 0.012f, 0.018f, 0.90f));
        fillRect(0.0f, H - barH, W, barH, rgba(0.01f, 0.012f, 0.018f, 0.90f));
        const D2D1_COLOR_F accent = kc.isFinalKill ? rgba(1.0f, 0.80f, 0.26f, 1.0f) : rgba(0.98f, 0.24f, 0.20f, 1.0f);
        // Top-left pulsing LIVE KILLCAM / FINAL KILLCAM badge + active slow-mo rate pill.
        const float bx = sc(28), by = (barH - sc(28)) * 0.5f;
        const float pulse = 0.55f + 0.45f * std::sin(frameTime_ * 9.0f);
        fillCircle(bx + sc(8), by + sc(14), sc(5.0f), rgba(accent.r, accent.g, accent.b, pulse));
        const std::string hdr = kc.isFinalKill ? "FINAL KILLCAM  \xC2\xB7  KILLER POV" : "KILLCAM REPLAY  \xC2\xB7  KILLER POV";
        textS(hdr, bx + sc(22), by, sc(380), sc(28), tfMed_, accent);
        if (kc.speedScale < 0.65f) {
            const float sw = sc(124), sh = sc(22);
            const float sx = W - sw - sc(28), sy = (barH - sh) * 0.5f;
            fillRound(sx, sy, sw, sh, sc(6), rgba(accent.r, accent.g, accent.b, 0.20f));
            strokeRound(sx + 0.5f, sy + 0.5f, sw - 1, sh - 1, sc(6), accent, sc(1.2f));
            text("0.3\xC3\x97 SLOW-MO", sx, sy, sw, sh, tfSmall_, accent, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        // Bottom bar: Killer + Weapon + Distance + Headshot + scrub timeline with lethal-hit notch!
        const WeaponSpec& kws = getWeaponSpec(kc.weapon);
        const char* wName = (kc.weapon != WeaponId::None && kws.name) ? kws.name : "Weapon";
        char info[160];
        std::snprintf(info, sizeof(info), "%s   \xC2\xB7   %s   \xC2\xB7   %.0f m%s",
                      kc.killerName.empty() ? "KILLER" : kc.killerName.c_str(), wName, kc.distanceM,
                      kc.headshot ? "   \xC2\xB7   HEADSHOT" : "");
        const float botY = H - barH;
        textS(info, sc(28), botY + sc(8), W - sc(220), sc(24), tfMed_, kWhite);
        if (!kc.isFinalKill) {
            text("LMB / Click to Skip", W - sc(210), botY + sc(10), sc(182), sc(22), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        const float tx = sc(28), tw = W - sc(56), ty = H - sc(16), th = sc(5);
        fillRound(tx, ty, tw, th, sc(2.5f), rgba(1.0f, 1.0f, 1.0f, 0.16f));
        const float prog = clampf(kc.cursor / std::max(0.1f, kc.duration), 0.0f, 1.0f);
        fillRound(tx, ty, tw * prog, th, sc(2.5f), accent);
        const float hitFrac = clampf(kc.hitTime / std::max(0.1f, kc.duration), 0.0f, 1.0f);
        fillRect(tx + tw * hitFrac - sc(1.5f), ty - sc(4), sc(3), th + sc(8), kWhite);
    } else if (s.slowMoTimer > 0.0f && s.phase != Phase::MatchOver) {
        const float inF = clampf((s.slowMoMax - s.slowMoTimer) / 0.22f, 0.0f, 1.0f);
        const float outF = clampf(s.slowMoTimer / 0.55f, 0.0f, 1.0f);
        const float smA = std::min(inF, outF);
        const float barH = H * 0.052f * smA;
        fillRect(0.0f, 0.0f, W, barH, rgba(0.01f, 0.012f, 0.018f, 0.88f * smA));
        fillRect(0.0f, H - barH, W, barH, rgba(0.01f, 0.012f, 0.018f, 0.88f * smA));
        if (!s.slowMoHeadline.empty()) {
            const float bw = std::max(sc(340), textWidth(s.slowMoHeadline, tfLarge_) + sc(64));
            const float bh = sc(40);
            const float bx = W * 0.5f - bw * 0.5f;
            const float by = H * 0.132f;
            fillRound(bx, by, bw, bh, sc(8), rgba(0.03f, 0.035f, 0.05f, 0.78f * smA));
            strokeRound(bx + 0.5f, by + 0.5f, bw - 1, bh - 1, sc(8), rgba(0.98f, 0.74f, 0.22f, 0.85f * smA), sc(1.6f));
            textS(s.slowMoHeadline, bx, by, bw, bh, tfLarge_, rgba(1.0f, 0.82f, 0.34f, smA), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    const bool inKillcam = s.killcam.active && s.phase != Phase::MatchOver;
    bool over = s.phase == Phase::MatchOver;
    if (!over && !inKillcam) {
        const Player* compassOwner = hudPlayer ? hudPlayer : local;
        if (compassOwner) drawCompass(s, *compassOwner, camYawRender_);
        if (s.firingRange) {
            drawFiringRangeHud(s);
        } else if (s.mode == GameMode::Versus) {
            drawVersusBar(s);
            drawVersusMarkers(s, local);
        } else {
            drawTopBar(s);
        }
        // Practice / Warmup compact tactical telemetry & tool hotkey strip
        if (s.practice.enabled && !s.firingRange) {
            static const char* kSkillNames[4] = {"RECRUIT", "VETERAN", "ELITE", "SPEC OPS"};
            const int sk = std::clamp(s.botSkill, 0, 3);
            const float pw = sc(332), ph = sc(84);
            const float px = sc(18), py = sc(216);
            glass(px, py, pw, ph, sc(10), 0.78f);
            strokeRound(px + 0.5f, py + 0.5f, pw - 1.0f, ph - 1.0f, sc(10), rgba(0.28f, 0.88f, 1.0f, 0.35f));
            fillRound(px, py + sc(10), sc(3.5f), ph - sc(20), sc(2), kCyan);
            char hdr[96];
            std::snprintf(hdr, sizeof(hdr), "PRACTICE MODE  \xC2\xB7  %s BOTS", kSkillNames[sk]);
            textS(hdr, px + sc(12), py + sc(6), pw - sc(20), sc(18), tfSmall_, kCyan);
            const int acc = s.practice.shotsFired > 0
                                ? static_cast<int>(std::lround(100.0f * s.practice.shotsHit / s.practice.shotsFired))
                                : 0;
            const int hs = s.practice.shotsHit > 0
                               ? static_cast<int>(std::lround(100.0f * s.practice.headshots / s.practice.shotsHit))
                               : 0;
            char statBuf[96];
            std::snprintf(statBuf, sizeof(statBuf), "KILLS %d   \xC2\xB7   ACC %d%%   \xC2\xB7   HS %d%%",
                          s.practice.kills, acc, hs);
            text(statBuf, px + sc(12), py + sc(26), pw - sc(20), sc(18), tfSmall_, kWhite);
            char ctl1[112];
            std::snprintf(ctl1, sizeof(ctl1), "[F6] Fire:%s  [F7] Freeze:%s  [O] Imp:%s",
                          s.enemyHoldFire ? "HOLD" : "LIVE",
                          s.pauseBots ? "ON" : "OFF",
                          s.practice.showImpacts ? "ON" : "OFF");
            text(ctl1, px + sc(12), py + sc(47), pw - sc(18), sc(16), tfTiny_, kAmber);
            text("[P] Place Bot at Crosshair   \xC2\xB7   [N] Rethrow Last Nade",
                 px + sc(12), py + sc(64), pw - sc(18), sc(16), tfTiny_, kDim);
        }
        // 3D Tactical Ping markers (Middle-click / V): pulsing chevron + callout + distance for team pings.
        if (local && !s.pings.empty()) {
            const Vec3 from = local->pos;
            for (const TacticalPing& pg : s.pings) {
                if (pg.team != local->team || pg.ttl <= 0.0f) continue;
                float sx, sy;
                Vec3 wp = pg.pos + Vec3{0.0f, pg.kind == PingKind::Enemy ? 1.4f : 0.45f, 0.0f};
                if (!worldToScreen(wp, sx, sy) || sx < 0 || sy < 0 || sx > W || sy > H) continue;
                const float fade = clampf(pg.ttl / 1.0f, 0.0f, 1.0f);
                const float pulse = 1.0f + 0.28f * std::sin((pg.maxTtl - pg.ttl) * 8.0f);
                D2D1_COLOR_F col = pg.kind == PingKind::Enemy  ? rgba(1.0f, 0.24f, 0.20f, 0.95f * fade)
                                 : pg.kind == PingKind::Defend ? rgba(0.98f, 0.68f, 0.16f, 0.95f * fade)
                                                               : rgba(0.28f, 0.86f, 1.0f, 0.95f * fade);
                const float r = sc(8) * pulse;
                line(sx, sy - r, sx + r, sy, col, sc(2.2f));
                line(sx + r, sy, sx, sy + r, col, sc(2.2f));
                line(sx, sy + r, sx - r, sy, col, sc(2.2f));
                line(sx - r, sy, sx, sy - r, col, sc(2.2f));
                fillCircle(sx, sy, sc(3.0f), col);
                const char* tag = pg.kind == PingKind::Enemy ? "ENEMY" : (pg.kind == PingKind::Defend ? "DEFEND" : "MOVE HERE");
                char buf[96];
                const int dM = static_cast<int>(std::lround(length(pg.pos - from)));
                if (!pg.callout.empty()) std::snprintf(buf, sizeof(buf), "%s · %s · %d m", tag, pg.callout.c_str(), dM);
                else std::snprintf(buf, sizeof(buf), "%s · %d m", tag, dM);
                textS(buf, sx - sc(110), sy + r + sc(4), sc(220), sc(20), tfSmall_, col, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }
    if (!inKillcam) {
        drawKillFeed(s, local ? local->id : -1);
        const Player* radarOwner = hudPlayer ? hudPlayer : local;
        if (radarOwner || fp.watchAi) {
            const Vec3* fcPos = (fp.watchAi && fp.spectateCam == SpectateCamMode::FreeCam) ? &fp.freeCamPos : nullptr;
            drawRadar(s, radarOwner, local ? local->id : -1, fp.watchAi, fcPos, fp.freeCamYaw);
        }
        if (hudPlayer && !fp.watchAi) {
            drawVitals(*hudPlayer);
            drawAmmo(*hudPlayer);
            if (!over && !s.firingRange) drawScorestreaks(s, *hudPlayer);
            if (!over) drawPrompts(s, *hudPlayer);
        }
        // 3D world icons over active Supply Drop Crates, Precision Artillery danger zones & Squad Orders ([F1..F5]).
        if (local && !over) {
            const SquadOrder& so = s.squadOrders[sideIndex(local->team)];
            if (so.kind != SquadOrderKind::None && so.ttl > 0.0f) {
                float sx, sy;
                if (worldToScreen(so.pos + Vec3{0.0f, 1.55f, 0.0f}, sx, sy) &&
                    sx >= sc(20) && sy >= sc(20) && sx <= W - sc(20) && sy <= H - sc(20)) {
                    const char* oName = so.kind == SquadOrderKind::FollowMe    ? "FOLLOW ME"
                                      : so.kind == SquadOrderKind::HoldHere    ? "HOLD SECTOR"
                                      : so.kind == SquadOrderKind::AttackPoint ? "ASSAULT TARGET"
                                      : so.kind == SquadOrderKind::BreachClear ? "BREACH & CLEAR"
                                                                               : "BACKUP RALLY";
                    const D2D1_COLOR_F oc = so.kind == SquadOrderKind::AttackPoint || so.kind == SquadOrderKind::BreachClear
                                                ? rgba(1.0f, 0.56f, 0.16f)
                                                : rgba(0.28f, 0.88f, 1.0f);
                    char ob[72];
                    std::snprintf(ob, sizeof(ob), "SQUAD: %s  \xC2\xB7  %.0fm", oName, length(so.pos - local->pos));
                    const float pw = textWidth(ob, tfSmall_) + sc(22), ph = sc(22);
                    fillRound(sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, sc(5), rgba(0.02f, 0.05f, 0.09f, 0.86f));
                    strokeRound(sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, sc(5), rgba(oc.r, oc.g, oc.b, 0.92f), sc(1.3f));
                    textS(ob, sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, tfSmall_, oc, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }
            for (const auto& cr : s.supplyCrates) {
                if (cr.opened || cr.team != local->team) continue;
                float sx, sy;
                if (!worldToScreen(cr.pos + Vec3{0.0f, 1.15f, 0.0f}, sx, sy)) continue;
                if (sx < sc(20) || sy < sc(20) || sx > W - sc(20) || sy > H - sc(20)) continue;
                char cb[64];
                std::snprintf(cb, sizeof(cb), "%s  \xC2\xB7  %.0fm", cr.landed ? "SUPPLY CRATE" : "AIRDROP INBOUND",
                              length(cr.pos - local->pos));
                const float pw = textWidth(cb, tfSmall_) + sc(22), ph = sc(22);
                fillRound(sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, sc(5), rgba(0.04f, 0.14f, 0.07f, 0.84f));
                strokeRound(sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, sc(5), rgba(0.32f, 0.96f, 0.48f, 0.90f));
                textS(cb, sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, tfSmall_, rgba(0.55f, 1.0f, 0.68f), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            for (const auto& as : s.artilleryStrikes) {
                float sx, sy;
                if (!worldToScreen(as.target + Vec3{0.0f, 1.8f, 0.0f}, sx, sy)) continue;
                if (sx < sc(20) || sy < sc(20) || sx > W - sc(20) || sy > H - sc(20)) continue;
                const float pulse = 0.65f + 0.35f * std::sin(frameTime_ * 12.0f);
                char ab[64];
                std::snprintf(ab, sizeof(ab), "ARTILLERY INBOUND  \xC2\xB7  %.0fm", length(as.target - local->pos));
                const float pw = textWidth(ab, tfSmall_) + sc(24), ph = sc(24);
                fillRound(sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, sc(5), rgba(0.24f, 0.03f, 0.03f, 0.86f * pulse));
                strokeRound(sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, sc(5), rgba(1.0f, 0.26f, 0.18f, 0.95f));
                textS(ab, sx - pw * 0.5f, sy - ph * 0.5f, pw, ph, tfSmall_, rgba(1.0f, 0.82f, 0.72f), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    // Squad Radio Callout Feed & compact [F1-F5] Squad Order status tucked cleanly above bottom-left vitals!
    if (local && !over && !inKillcam && !s.firingRange) {
        const float fx = sc(16);
        float fy = H - sc(118);
        const SquadOrder& so = s.squadOrders[sideIndex(local->team)];
        const char* actOrd = so.kind == SquadOrderKind::FollowMe    ? "FOLLOW ME"
                           : so.kind == SquadOrderKind::HoldHere    ? "HOLD SECTOR"
                           : so.kind == SquadOrderKind::AttackPoint ? "ATTACK MARK"
                           : so.kind == SquadOrderKind::BreachClear ? "BREACH & CLEAR"
                           : so.kind == SquadOrderKind::NeedBackup  ? "NEED BACKUP"
                                                                    : nullptr;
        const std::string barTxt = actOrd
            ? (std::string("SQUAD ORDER: ") + actOrd + (gamepadActive_ ? "  \xC2\xB7  [D-LEFT] CYCLE" : "  \xC2\xB7  [F1-F5] COMMS"))
            : (gamepadActive_ ? "[D-LEFT] SQUAD ORDERS  \xC2\xB7  [D-UP/R/DN] STREAKS  \xC2\xB7  [LT/RT] AIM/FIRE"
                              : "[F1] FOLLOW  [F2] HOLD  [F3] ATTACK  [F4] BREACH  [F5] BACKUP");
        const float bw = textWidth(barTxt, tfTiny_) + sc(18), bh = sc(20);
        glass(fx, fy, bw, bh, sc(5), actOrd ? 0.80f : 0.46f);
        if (actOrd) strokeRound(fx + 0.5f, fy + 0.5f, bw - 1, bh - 1, sc(5), rgba(0.28f, 0.88f, 1.0f, 0.72f));
        text(barTxt, fx + sc(9), fy, bw - sc(18), bh, tfTiny_, actOrd ? kCyan : rgba(0.70f, 0.74f, 0.80f, 0.75f));

        float ry = fy - sc(6);
        if (fp.chatOpen) {
            const float cw = sc(390), ch = sc(34);
            ry -= ch + sc(4);
            fillRound(fx, ry, cw, ch, sc(6), rgba(0.02f, 0.03f, 0.05f, 0.92f));
            const D2D1_COLOR_F chCol = fp.chatTeamOnly ? kCyan : kAmber;
            strokeRound(fx + 0.5f, ry + 0.5f, cw - 1, ch - 1, sc(6), rgba(chCol.r, chCol.g, chCol.b, 0.85f));
            const char* chTag = fp.chatTeamOnly ? "TEAM" : "ALL";
            fillRound(fx + sc(6), ry + sc(6), sc(50), ch - sc(12), sc(4), rgba(chCol.r * 0.25f, chCol.g * 0.25f, chCol.b * 0.25f, 0.95f));
            text(chTag, fx + sc(6), ry + sc(6), sc(50), ch - sc(12), tfTiny_, chCol, DWRITE_TEXT_ALIGNMENT_CENTER);
            const std::string cur = fp.chatInput + (std::fmod(frameTime_, 1.0f) < 0.55f ? "_" : "");
            text(fp.chatInput.empty() ? "Type message... (Tab: channel, Enter: send)" : cur,
                 fx + sc(64), ry, cw - sc(74), ch, tfSmall_, fp.chatInput.empty() ? kDim : kWhite);
        }
        for (int i = static_cast<int>(s.radioFeed.size()) - 1; i >= 0; --i) {
            const RadioCallout& rc = s.radioFeed[i];
            if (rc.team != local->team || rc.ttl <= 0.0f) continue;
            const float a = clampf(rc.ttl / 0.8f, 0.0f, 1.0f);
            const std::string lineStr = rc.speaker + ": " + rc.text;
            const float rw = textWidth(lineStr, tfSmall_) + sc(22), rh = sc(22);
            ry -= rh + sc(3);
            fillRound(fx, ry, rw, rh, sc(5), rgba(0.02f, 0.03f, 0.05f, 0.74f * a));
            fillRect(fx, ry + sc(4), sc(3), rh - sc(8), rgba(0.30f, 0.86f, 1.0f, 0.90f * a));
            textS(lineStr, fx + sc(10), ry, rw - sc(16), rh, tfSmall_, rgba(0.92f, 0.96f, 1.0f, a));
        }
        // In-Game Text Chat Feed ([ALL] / [TEAM]) stacked cleanly above the radio callout feed.
        for (int i = static_cast<int>(s.chatFeed.size()) - 1; i >= 0; --i) {
            const GameState::ChatMessage& cm = s.chatFeed[i];
            if (cm.ttl <= 0.0f && !fp.chatOpen) continue;
            if (cm.teamOnly && cm.team != local->team) continue;
            const float a = fp.chatOpen ? 1.0f : clampf(cm.ttl / 1.0f, 0.0f, 1.0f);
            const std::string tag = cm.teamOnly ? "[TEAM] " : "[ALL] ";
            const std::string lineStr = tag + cm.sender + ": " + cm.text;
            const float rw = std::min(sc(460), textWidth(lineStr, tfSmall_) + sc(24)), rh = sc(22);
            ry -= rh + sc(3);
            fillRound(fx, ry, rw, rh, sc(5), rgba(0.02f, 0.025f, 0.04f, 0.78f * a));
            const D2D1_COLOR_F tc = cm.teamOnly ? kCyan : teamColor(cm.team);
            fillRect(fx, ry + sc(4), sc(3), rh - sc(8), rgba(tc.r, tc.g, tc.b, 0.92f * a));
            textS(lineStr, fx + sc(10), ry, rw - sc(16), rh, tfSmall_, rgba(0.96f, 0.97f, 1.0f, a));
        }
    }

    if (s.bannerTtl > 0.0f && !s.banner.empty() && s.phase != Phase::MatchOver) {
        float a = clampf(s.bannerTtl / 0.4f, 0.0f, 1.0f);
        float bw = std::max(sc(560), textWidth(s.banner, tfLarge_) + sc(80));
        float by = H * 0.17f;
        D2D1_COLOR_F band = rgba(0.03f, 0.03f, 0.04f, 0.55f * a);
        if (!s.roundHistory.empty() && s.phase == Phase::Post) {
            D2D1_COLOR_F tc = teamColor(s.roundHistory.back().winner);
            band = rgba(tc.r * 0.35f, tc.g * 0.35f, tc.b * 0.35f, 0.75f * a);
        }
        fillRound(W * 0.5f - bw * 0.5f, by, bw, sc(64), sc(14), band);
        strokeRound(W * 0.5f - bw * 0.5f + 0.5f, by + 0.5f, bw - 1, sc(63), sc(14), rgba(1, 1, 1, 0.12f * a));
        textS(s.banner, W * 0.5f - bw * 0.5f, by, bw, sc(64), tfLarge_, rgba(1, 1, 1, a), DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    if ((fp.watchAi || (local && !local->alive)) && s.phase != Phase::MatchOver) {
        const Player* spec = findPlayer(s, fp.viewerId);
        const bool spectatingOther = fp.watchAi ||
                                     (spec && spec->alive && (!local || spec->id != local->id)) ||
                                     (fp.spectateCam == SpectateCamMode::FreeCam);
        // Spectator Tactical X-Ray silhouettes: corner brackets + name + HP mini-bar (+ live AI intent in Watch AI!)
        if (spectatingOther && fp.spectateXray && !inKillcam) {
            const bool showAll = fp.watchAi || (fp.spectateCam == SpectateCamMode::FreeCam);
            for (const Player& p : s.players) {
                if (!p.alive) continue;
                if (!showAll && local && p.team != local->team) continue;
                if (fp.spectateCam == SpectateCamMode::FirstPerson && spec && p.id == spec->id) continue;
                float hx, hy, fx0, fy0;
                const float hY = lerpf(lerpf(1.82f, 1.32f, p.duck), 0.60f, p.prone);
                if (!worldToScreen(p.pos + Vec3{0.0f, hY, 0.0f}, hx, hy)) continue;
                if (!worldToScreen(p.pos + Vec3{0.0f, 0.04f, 0.0f}, fx0, fy0)) continue;
                if (hx < sc(10) || hx > W - sc(10) || hy < sc(10) || hy > H - sc(10)) continue;
                const float bh = clampf(fy0 - hy, sc(26), sc(240));
                const float bw = bh * 0.48f;
                const float bx = hx - bw * 0.5f, by = hy;
                const bool isStuck = fp.watchAi && p.bot.stuckTimer > 1.2f;
                const D2D1_COLOR_F xc = isStuck ? kRed : teamColor(p.team);
                const D2D1_COLOR_F xBright = rgba(xc.r, xc.g, xc.b, 0.90f);
                const float cl = std::max(sc(6), bw * 0.24f);
                // Crisp corner brackets
                fillRect(bx, by, cl, sc(2), xBright);
                fillRect(bx, by, sc(2), cl, xBright);
                fillRect(bx + bw - cl, by, cl, sc(2), xBright);
                fillRect(bx + bw - sc(2), by, sc(2), cl, xBright);
                fillRect(bx, by + bh - sc(2), cl, sc(2), xBright);
                fillRect(bx, by + bh - cl, sc(2), cl, xBright);
                fillRect(bx + bw - cl, by + bh - sc(2), cl, sc(2), xBright);
                fillRect(bx + bw - sc(2), by + bh - cl, sc(2), cl, xBright);
                // Name + HP bar (+ live AI state tag in Watch AI mode)
                const AiIntentTag intent = fp.watchAi ? classifyBotIntent(s, p) : AiIntentTag{"", kWhite};
                const std::string tagLine = fp.watchAi ? (p.name + "  \xC2\xB7  " + intent.shortLbl) : p.name;
                const float tw = std::max(sc(78), textWidth(tagLine, tfTiny_) + sc(12));
                fillRound(hx - tw * 0.5f, by - sc(21), tw, sc(17), sc(3),
                          isStuck ? rgba(0.28f, 0.02f, 0.02f, 0.86f) : rgba(0.02f, 0.03f, 0.05f, 0.74f));
                text(tagLine, hx - tw * 0.5f, by - sc(22), tw, sc(15), tfTiny_, isStuck ? rgba(1.0f, 0.65f, 0.60f) : xBright,
                     DWRITE_TEXT_ALIGNMENT_CENTER);
                const float hpFrac = clampf(p.health / 100.0f, 0.0f, 1.0f);
                fillRect(hx - tw * 0.42f, by - sc(6), tw * 0.84f, sc(2.5f), rgba(0, 0, 0, 0.65f));
                fillRect(hx - tw * 0.42f, by - sc(6), tw * 0.84f * hpFrac, sc(2.5f), hpFrac > 0.35f ? rgba(0.28f, 0.94f, 0.52f) : kRed);
            }
        }

        if (fp.watchAi && fp.watchTelemetry && !inKillcam) {
            drawWatchAiTelemetry(s, fp, spec);
        }

        const bool showElim = local && local->deathReport.valid && local->deathReport.reportT > 0.0f;
        const float pw = fp.watchAi ? sc(720) : (spectatingOther ? sc(560) : sc(460));
        const float ph = fp.watchAi ? sc(116) : (spectatingOther ? sc(104) : sc(70));
        const float px = W * 0.5f - pw * 0.5f, py = H - ph - sc(16);
        if (showElim) drawDeathReport(s, *local, py);
        glass(px, py, pw, ph, sc(12), 0.86f);
        const bool versus = s.mode == GameMode::Versus, respawning = s.mode == GameMode::Strike || versus;
        if (local && respawning && local->respawnTimer >= 0.0f) { // how long until back in
            const float delay = versus ? VersusConfig::kRespawnDelay : StrikeConfig::kRespawnDelay;
            const float f = clampf(1.0f - local->respawnTimer / delay, 0.0f, 1.0f);
            const float bw = pw - sc(72);
            fillRound(px + sc(36), py + ph - sc(8), bw, sc(4), sc(2), rgba(1, 1, 1, 0.12f));
            if (f > 0.0f) fillRound(px + sc(36), py + ph - sc(8), std::max(sc(4), bw * f), sc(4), sc(2), kAmber);
        }
        if (spectatingOther) {
            const D2D1_COLOR_F tc = (fp.spectateCam == SpectateCamMode::FreeCam || !spec) ? kCyan : teamColor(spec->team);
            fillRound(px + sc(1), py + sc(10), sc(4), ph - sc(20), sc(2), tc);
            const char* camLbl = fp.spectateCam == SpectateCamMode::ThirdPerson ? "3RD PERSON"
                               : fp.spectateCam == SpectateCamMode::FreeCam     ? "FREE-CAM"
                                                                                : "1ST PERSON";
            // Top-right status pills: Camera Mode, X-Ray, plus Watch AI Auto-Cam & Sim Speed/Pause!
            float pillRight = px + pw - sc(14);
            auto drawPill = [&](const char* lbl, float w, D2D1_COLOR_F fg, D2D1_COLOR_F bg, D2D1_COLOR_F border) {
                pillRight -= w;
                fillRound(pillRight, py + sc(10), w, sc(20), sc(4), bg);
                strokeRound(pillRight, py + sc(10), w, sc(20), sc(4), border);
                text(lbl, pillRight, py + sc(10), w, sc(20), tfTiny_, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
                pillRight -= sc(7);
            };
            drawPill(camLbl, sc(92), kCyan, rgba(0.26f, 0.86f, 1.0f, 0.18f), rgba(0.26f, 0.86f, 1.0f, 0.65f));
            drawPill(fp.spectateXray ? "X-RAY ON" : "X-RAY OFF", sc(78),
                     fp.spectateXray ? rgba(0.32f, 0.96f, 0.62f) : kDim,
                     fp.spectateXray ? rgba(0.26f, 0.92f, 0.56f, 0.18f) : rgba(1, 1, 1, 0.06f),
                     fp.spectateXray ? rgba(0.26f, 0.92f, 0.56f, 0.55f) : rgba(1, 1, 1, 0.12f));
            if (fp.watchAi) {
                drawPill(fp.watchAutoCam ? "AUTO-CAM" : "MANUAL", sc(76),
                         fp.watchAutoCam ? kAmber : kDim,
                         fp.watchAutoCam ? rgba(0.98f, 0.64f, 0.16f, 0.20f) : rgba(1, 1, 1, 0.06f),
                         fp.watchAutoCam ? rgba(0.98f, 0.64f, 0.16f, 0.60f) : rgba(1, 1, 1, 0.12f));
                char spdLbl[24];
                if (fp.watchPaused) std::snprintf(spdLbl, sizeof(spdLbl), "PAUSED");
                else std::snprintf(spdLbl, sizeof(spdLbl), "%.2gx", fp.watchSpeed);
                const bool fastOrSlow = fp.watchPaused || std::fabs(fp.watchSpeed - 1.0f) > 0.05f;
                drawPill(spdLbl, sc(58),
                         fp.watchPaused ? kRed : (fastOrSlow ? kAmber : kWhite),
                         fp.watchPaused ? rgba(0.92f, 0.22f, 0.18f, 0.24f) : rgba(1, 1, 1, 0.08f),
                         fp.watchPaused ? rgba(0.92f, 0.25f, 0.20f, 0.72f) : rgba(1, 1, 1, 0.18f));
            }

            if (fp.spectateCam == SpectateCamMode::FreeCam || !spec || !spec->alive) {
                text(fp.watchAi ? "AI MONITOR  \xC2\xB7  FREE-CAM" : "BROADCAST FREE-CAM", px + sc(18), py + sc(8), pillRight - (px + sc(18)), sc(28), tfMed_, kCyan);
                text("WASD: Fly  \xC2\xB7  Shift: Fast  \xC2\xB7  E/Q: Up/Down  \xC2\xB7  Mouse: Look  \xC2\xB7  SPACE: Switch Cam",
                     px + sc(18), py + sc(48), pw - sc(36), sc(24), tfSmall_, kDim);
            } else {
                char hdr[112];
                std::snprintf(hdr, sizeof(hdr), "%s  %s  (%s)",
                              fp.watchAi ? "WATCHING AI" : "SPECTATING", spec->name.c_str(), teamName(spec->team));
                text(hdr, px + sc(18), py + sc(7), std::max(sc(160), pillRight - (px + sc(18))), sc(28), tfMed_, tc);
                // Live HP + Armor bars & Weapon + K/D telemetry row
                const float midY = py + sc(40);
                const float hpFrac = clampf(spec->health / 100.0f, 0.0f, 1.0f);
                const float arFrac = clampf(spec->armor / 100.0f, 0.0f, 1.0f);
                char vitBuf[64];
                std::snprintf(vitBuf, sizeof(vitBuf), "HP %d   ARM %d", static_cast<int>(std::ceil(spec->health)), static_cast<int>(std::ceil(spec->armor)));
                text(vitBuf, px + sc(18), midY - sc(2), sc(145), sc(18), tfSmall_, kWhite);
                fillRound(px + sc(18), midY + sc(18), sc(118), sc(5), sc(2), rgba(1, 1, 1, 0.14f));
                fillRound(px + sc(18), midY + sc(18), sc(118) * hpFrac, sc(5), sc(2), hpFrac > 0.35f ? rgba(0.28f, 0.94f, 0.56f) : kRed);
                fillRound(px + sc(142), midY + sc(18), sc(58), sc(5), sc(2), rgba(1, 1, 1, 0.14f));
                if (arFrac > 0.0f) fillRound(px + sc(142), midY + sc(18), sc(58) * arFrac, sc(5), sc(2), kCyan);

                const WeaponSpec& wsp = getWeaponSpec(spec->activeWeapon());
                char wBuf[96];
                if (wsp.magSize > 0) {
                    const int mag = spec->activeSlot == WeaponSlot::Secondary ? spec->secondaryMag : spec->primaryMag;
                    const int res = spec->activeSlot == WeaponSlot::Secondary ? spec->secondaryReserve : spec->primaryReserve;
                    std::snprintf(wBuf, sizeof(wBuf), "%s  (%d/%d)   \xC2\xB7   %dK / %dD", wsp.name, mag, res, spec->kills, spec->deaths);
                } else {
                    std::snprintf(wBuf, sizeof(wBuf), "%s   \xC2\xB7   %dK / %dD", wsp.name, spec->kills, spec->deaths);
                }
                text(wBuf, px + sc(212), midY + sc(1), pw - sc(228), sc(22), tfSmall_, rgba(0.92f, 0.95f, 1.0f), DWRITE_TEXT_ALIGNMENT_TRAILING);

                if (fp.watchAi) {
                    std::string aiDetail;
                    const AiIntentTag tag = classifyBotIntent(s, *spec, &aiDetail);
                    text("AI BRAIN:  " + aiDetail, px + sc(18), py + sc(67), pw - sc(36), sc(18), tfSmall_, tag.col);
                }
            }
            const std::string lbKey = activeBinds_ ? keyName(activeBinds_->key(BindAction::Scoreboard)) : "TAB";
            std::string sub;
            if (fp.watchAi) {
                sub = "LMB/RMB or 1-0: Bot  \xC2\xB7  SPACE: Cam  \xC2\xB7  R: Auto-Cam  \xC2\xB7  X: X-Ray  \xC2\xB7  V: Panel  \xC2\xB7  -/=: Speed  \xC2\xB7  P: Pause  \xC2\xB7  " + lbKey + ": Board";
            } else {
                sub = "LMB/RMB: Player  \xC2\xB7  SPACE: Camera  \xC2\xB7  X: X-Ray  \xC2\xB7  " + lbKey + ": Board";
                if (local && respawning && local->respawnTimer >= 0.0f)
                    sub = "Respawn " + std::to_string(static_cast<int>(std::ceil(local->respawnTimer))) + "s  \xC2\xB7  " + sub;
            }
            text(sub, px + sc(12), py + ph - sc(25), pw - sc(24), sc(18), tfTiny_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (local && respawning) {
            const bool back = local->respawnTimer >= 0.0f;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "RESPAWNING IN %d", static_cast<int>(std::ceil(std::max(0.0f, local->respawnTimer))));
            text(back ? buf : "OUT OF RESPAWNS", px, py + sc(4), pw, sc(32), tfMed_, back ? kAmber : kRed, DWRITE_TEXT_ALIGNMENT_CENTER);
            char sub[64];
            if (versus) std::snprintf(sub, sizeof(sub), back ? "%d respawn%s left after this one" : "Your team fights on without you",
                                      local->respawnsLeft, local->respawnsLeft == 1 ? "" : "s");
            else std::snprintf(sub, sizeof(sub), "%s", back ? "The squad's respawns are shared" : "The squad fights on without you");
            text(sub, px, py + sc(35), pw, sc(22), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            text("YOU ARE DEAD", px, py + sc(4), pw, sc(32), tfMed_, kRed, DWRITE_TEXT_ALIGNMENT_CENTER);
            text("Waiting for the next round", px, py + sc(35), pw, sc(22), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    if (viewer && viewer->blindTimer > 0.0f && !flashSrv_) {
        float a = clampf(viewer->blindTimer / 1.4f, 0.0f, 1.0f);
        fillRect(0, 0, W, H, rgba(1, 1, 1, a * 0.985f));
    }
    // Supersonic bullet near-miss directional peripheral flash (subtle tactical whiz feedback on left/right edge).
    if (nearMissT_ > 0.0f && viewer && viewer->alive && !inKillcam) {
        const float na = clampf(nearMissT_ / 0.36f, 0.0f, 1.0f);
        const float sw = sc(84);
        if (nearMissSide_ < 0.0f) {
            fillGradient(0.0f, H * 0.18f, sw, H * 0.64f, rgba(0.75f, 0.92f, 1.0f, 0.24f * na), rgba(0.75f, 0.92f, 1.0f, 0.0f), false);
        } else {
            fillGradient(W - sw, H * 0.18f, sw, H * 0.64f, rgba(0.75f, 0.92f, 1.0f, 0.0f), rgba(0.75f, 0.92f, 1.0f, 0.24f * na), false);
        }
    }

    const bool lbToggle = fp.settings ? fp.settings->leaderboardToggle : true;
    if (fp.radialOpen && local && local->alive && !inKillcam && !over && !fp.buyOpen && fp.mode == ScreenMode::Playing) {
        drawRadialWheel(s, *local, fp.radialSector, fp.radialX, fp.radialY);
    }
    if (fp.buyOpen && local && local->alive) drawBuyMenu(s, *local, fp.mouse);
    if (s.phase == Phase::MatchOver) {
        drawScoreboard(s, local ? local->id : -1, lbToggle);
        drawMatchOver(s, fp.mouse, fp.watchAi);
    } else if (fp.scoreboardOpen) {
        drawScoreboard(s, local ? local->id : -1, lbToggle);
    }

    if (fp.mode == ScreenMode::Paused)
        drawPauseMenu(*fp.settings, fp.muted, fp.editorTest, fp.mouse, fp.netClient, fp.settingsTab, false, fp.rebindAction,
                      fp.keybindScroll, fp.levelName, fp.botBrainSummary);

    if (fp.settings && fp.settings->showFps) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f FPS", fp.fps);
        text(buf, W - sc(110), sc(2), sc(104), sc(20), tfSmall_, rgba(0.85f, 0.85f, 0.85f, 0.7f), DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    if (fp.perf.enabled) drawPerfOverlay(fp);
}

void Renderer::drawPerfOverlay(const FrameParams& fp) {
    const float W = float(width_);
    const float pw = sc(304), ph = sc(168);
    const float px = W - pw - sc(16), py = sc(34);
    glass(px, py, pw, ph, sc(10), 0.86f);
    strokeRound(px + 0.5f, py + 0.5f, pw - 1, ph - 1, sc(10), rgba(0.28f, 0.88f, 1.0f, 0.36f));
    fillRound(px + sc(1), py + sc(10), sc(3.5f), sc(20), sc(2), kCyan);

    // Compute live avg ms and 1% low FPS from rolling frame-time history.
    float avgMs = fp.fps > 1.0f ? (1000.0f / fp.fps) : 16.6f;
    float p99Ms = avgMs;
    if (frameMsCount_ > 0) {
        float tmp[kPerfHist];
        float sum = 0.0f;
        for (int i = 0; i < frameMsCount_; ++i) {
            tmp[i] = frameMsHist_[i];
            sum += tmp[i];
        }
        avgMs = sum / static_cast<float>(frameMsCount_);
        std::sort(tmp, tmp + frameMsCount_);
        const int idx99 = std::min(frameMsCount_ - 1, static_cast<int>(std::floor(frameMsCount_ * 0.99f)));
        p99Ms = tmp[idx99];
    }
    const float low1Fps = p99Ms > 0.1f ? (1000.0f / p99Ms) : fp.fps;

    text("PERF TELEMETRY  [F10]", px + sc(14), py + sc(8), sc(170), sc(20), tfTiny_, kCyan);
    char hdr[48];
    std::snprintf(hdr, sizeof(hdr), "%.0f FPS  (1%% %.0f)", fp.fps, low1Fps);
    text(hdr, px + sc(14), py + sc(8), pw - sc(26), sc(20), tfTiny_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);

    // Real-time 96-sample frame-time bar sparkline (0..33.3 ms scale with 120Hz & 60Hz guide lines).
    const float gx = px + sc(14), gy = py + sc(34), gw = pw - sc(28), gh = sc(68);
    fillRound(gx, gy, gw, gh, sc(5), rgba(0.015f, 0.022f, 0.032f, 0.85f));
    const float y120 = gy + gh * (1.0f - 8.33f / 33.33f);
    const float y60 = gy + gh * (1.0f - 16.67f / 33.33f);
    fillRect(gx + sc(2), y120, gw - sc(4), 1.0f, rgba(0.28f, 0.94f, 0.56f, 0.28f));
    fillRect(gx + sc(2), y60, gw - sc(4), 1.0f, rgba(0.98f, 0.68f, 0.16f, 0.32f));
    text("60", gx + sc(4), y60 - sc(13), sc(24), sc(14), tfTiny_, rgba(0.98f, 0.68f, 0.16f, 0.65f));
    text("120", gx + sc(4), y120 - sc(13), sc(28), sc(14), tfTiny_, rgba(0.28f, 0.94f, 0.56f, 0.65f));

    const float barW = (gw - sc(6)) / static_cast<float>(kPerfHist);
    for (int i = 0; i < frameMsCount_; ++i) {
        const int idx = (frameMsHead_ - frameMsCount_ + i + kPerfHist * 2) % kPerfHist;
        const float ms = clampf(frameMsHist_[idx], 0.5f, 33.33f);
        const float bh = std::max(sc(2), (ms / 33.33f) * (gh - sc(4)));
        const D2D1_COLOR_F bc = ms <= 8.5f  ? rgba(0.26f, 0.94f, 0.56f, 0.90f)
                              : ms <= 16.8f ? rgba(0.28f, 0.84f, 1.0f, 0.90f)
                              : ms <= 25.0f ? rgba(0.98f, 0.68f, 0.16f, 0.92f)
                                            : rgba(1.0f, 0.30f, 0.24f, 0.95f);
        fillRect(gx + sc(3) + i * barW, gy + gh - sc(2) - bh, std::max(1.0f, barW - 0.8f), bh, bc);
    }

    char row1[96];
    std::snprintf(row1, sizeof(row1), "AVG %.1fms   SIM %.2fms   GPU/REN %.2fms", avgMs, fp.perf.simMs, fp.perf.renderMs);
    text(row1, px + sc(14), py + sc(108), pw - sc(28), sc(18), tfTiny_, kWhite);

    char row2[96];
    std::snprintf(row2, sizeof(row2), "DRAWS %d   PARTICLES %zu   LIGHTS %zu",
                  lastDrawCalls_, particles_.count(), dynLights_.size());
    text(row2, px + sc(14), py + sc(126), pw - sc(28), sc(18), tfTiny_, kDim);

    fillRect(px + sc(14), py + sc(145), pw - sc(28), 1.0f, kEdge);
    char netBuf[96];
    if (fp.perf.netActive) {
        std::snprintf(netBuf, sizeof(netBuf), "NET  RTT %dms  \xC2\xB7  JIT %.1fms  \xC2\xB7  LOSS %.1f%%  \xC2\xB7  64Hz",
                      fp.perf.netRttMs, fp.perf.netJitterMs, fp.perf.netLossPct);
        text(netBuf, px + sc(14), py + sc(148), pw - sc(28), sc(18), tfTiny_, fp.perf.netLossPct > 2.0f ? kAmber : kGreen);
    } else {
        std::snprintf(netBuf, sizeof(netBuf), "LOCAL SIM  \xC2\xB7  64Hz TICK  \xC2\xB7  %dx%d  \xC2\xB7  %ux MSAA", sceneW_, sceneH_, msaaSamples_);
        text(netBuf, px + sc(14), py + sc(148), pw - sc(28), sc(18), tfTiny_, kCyan);
    }
}

void Renderer::drawCrosshair(const Player& p, bool followRecoil) {
    WeaponId w = p.activeWeapon();
    const WeaponSpec& spec = getWeaponSpec(w);
    float cx = width_ * 0.5f, cy = height_ * 0.5f;
    const float fov = viewFov(&p);
    const float pxPerTan = (height_ * 0.5f) / std::max(0.05f, std::tan(fov * 0.5f));
    // The centred hold's hip aim point (Player::hipAimDrop) is under the middle; aiming brings it back up.
    if (p.hipAimDrop > 0.0f && spec.magSize > 0 && spec.category != WeaponCategory::Grenade && spec.category != WeaponCategory::Bomb) {
        const float down = p.scopeLevel == 0 ? 1.0f - clampf(scopeBlend_, 0.0f, 1.0f) : 0.0f;
        cy += std::tan(p.hipAimDrop) * pxPerTan * down;
    }
    // CS2 Follow-Recoil Crosshair (cl_crosshair_recoil): shift reticle dynamically to match live bullet punch trajectory!
    if (followRecoil && spec.magSize > 0 && spec.category != WeaponCategory::Grenade &&
        spec.category != WeaponCategory::Bomb && spec.category != WeaponCategory::Sniper) {
        cx += clampf(std::tan(p.aimPunchYaw) * pxPerTan, -width_ * 0.25f, width_ * 0.25f);
        cy -= clampf(std::tan(p.aimPunchPitch) * pxPerTan, -height_ * 0.25f, height_ * 0.25f);
    }
    float sprintAlpha = p.sprinting ? 0.42f : 0.95f;
    const bool useRed = gunUsesRedDot(w);
    D2D1_COLOR_F col = useRed ? rgba(1.0f, 0.22f, 0.14f, sprintAlpha) : rgba(0.28f, 1.0f, 0.36f, sprintAlpha);
    D2D1_COLOR_F out = rgba(0.0f, 0.0f, 0.0f, 0.7f * sprintAlpha);
    if (spec.category == WeaponCategory::Sniper) {
        float d = std::max(2.0f, sc(2.2f));
        fillRect(cx - d, cy - d, d * 2.0f, d * 2.0f, out);
        fillRect(cx - d * 0.5f, cy - d * 0.5f, d, d, col);
        return;
    }
    float spread = (spec.category == WeaponCategory::Melee || spec.category == WeaponCategory::Grenade ||
                    spec.category == WeaponCategory::Bomb)
                       ? 0.0f
                       : computeWeaponSpread(p);
    float px = std::tan(spread) * pxPerTan;
    float gap = clampf(sc(4.0f) + px * 0.6f, sc(4.0f), sc(70.0f));
    float len = sc(8.0f);
    float th = std::max(2.0f, sc(2.0f));
    auto bar = [&](float x, float y, float w, float h) {
        fillRect(x - 1, y - 1, w + 2, h + 2, out);
        fillRect(x, y, w, h, col);
    };
    bar(cx - gap - len, cy - th * 0.5f, len, th);
    bar(cx + gap, cy - th * 0.5f, len, th);
    bar(cx - th * 0.5f, cy - gap - len, th, len);
    bar(cx - th * 0.5f, cy + gap, th, len);
}

void Renderer::drawHitMarker(const Player& p) {
    if (hitMarkerT_ <= 0.005f) return;
    float cx = width_ * 0.5f, cy = height_ * 0.5f;
    const WeaponSpec& spec = getWeaponSpec(p.activeWeapon());
    if (p.hipAimDrop > 0.0f && spec.magSize > 0 && spec.category != WeaponCategory::Grenade && spec.category != WeaponCategory::Bomb) {
        const float down = p.scopeLevel == 0 ? 1.0f - clampf(scopeBlend_, 0.0f, 1.0f) : 0.0f;
        cy += std::tan(p.hipAimDrop) / std::tan(viewFov(&p) * 0.5f) * (height_ * 0.5f) * down;
    }
    const float maxT = hitMarkerKill_ ? 0.32f : 0.22f;
    const float f = clampf(hitMarkerT_ / maxT, 0.0f, 1.0f);
    const float a = std::min(1.0f, f * 1.55f);
    const float punch = std::pow(f, 0.65f);
    const float r0 = sc(hitMarkerHead_ ? 6.5f : 5.0f) + sc(hitMarkerKill_ ? 6.5f : 4.5f) * punch;
    const float r1 = r0 + sc(hitMarkerKill_ ? 12.5f : 9.0f);
    const float th = std::max(1.8f, sc(hitMarkerKill_ ? 2.8f : 2.2f));
    const bool armorHit = hitMarkerArmor_ > 0;
    const bool armorBreak = hitMarkerArmor_ >= 2;
    const D2D1_COLOR_F c = hitMarkerKill_ ? rgba(0.98f, 0.22f, 0.16f, a)
                           : hitMarkerHead_ ? rgba(1.0f, 0.78f, 0.20f, a)
                           : armorHit       ? rgba(0.32f, 0.80f, 1.0f, a)
                                            : rgba(1.0f, 1.0f, 1.0f, a);
    const D2D1_COLOR_F sh = rgba(0.0f, 0.0f, 0.0f, 0.72f * a);
    for (int k = 0; k < 4; ++k) {
        float sx = (k & 1) ? 1.0f : -1.0f;
        float sy = (k & 2) ? 1.0f : -1.0f;
        line(cx + sx * r0, cy + sy * r0, cx + sx * r1, cy + sy * r1, sh, th + 2.2f);
        line(cx + sx * r0, cy + sy * r0, cx + sx * r1, cy + sy * r1, c, th);
        if (hitMarkerHead_) {
            // Double outer crimson-gold chevron tick for unmistakable headshot confirmation.
            const D2D1_COLOR_F hc = hitMarkerKill_ ? rgba(1.0f, 0.84f, 0.28f, a) : rgba(0.98f, 0.24f, 0.18f, a);
            line(cx + sx * (r1 + sc(3.5f)), cy + sy * (r1 + sc(3.5f)), cx + sx * (r1 + sc(8.0f)), cy + sy * (r1 + sc(8.0f)), sh, th + 1.4f);
            line(cx + sx * (r1 + sc(3.5f)), cy + sy * (r1 + sc(3.5f)), cx + sx * (r1 + sc(8.0f)), cy + sy * (r1 + sc(8.0f)), hc, th * 0.9f);
        }
    }
    // Electric-blue Kevlar shield / cracked-armor micro-chevrons flanking the reticle.
    if (armorHit && !hitMarkerKill_) {
        const float ar = r1 + sc(armorBreak ? 6.0f : 3.5f);
        const D2D1_COLOR_F ac = rgba(0.28f, 0.82f, 1.0f, a * 0.92f);
        line(cx - ar - sc(5), cy - sc(4), cx - ar, cy, ac, sc(1.9f));
        line(cx - ar - sc(5), cy + sc(4), cx - ar, cy, ac, sc(1.9f));
        line(cx + ar + sc(5), cy - sc(4), cx + ar, cy, ac, sc(1.9f));
        line(cx + ar + sc(5), cy + sc(4), cx + ar, cy, ac, sc(1.9f));
        if (armorBreak) {
            // Shattered Kevlar horizontal crack ticks!
            line(cx - ar - sc(10), cy - sc(6), cx - ar - sc(6), cy - sc(2), rgba(0.75f, 0.94f, 1.0f, a), sc(1.7f));
            line(cx + ar + sc(10), cy + sc(6), cx + ar + sc(6), cy + sc(2), rgba(0.75f, 0.94f, 1.0f, a), sc(1.7f));
        }
    }
    // Pulsing crimson diamond ring on kill-confirm!
    if (hitMarkerKill_) {
        const float dr = sc(10.0f) + sc(12.0f) * (1.0f - punch);
        const D2D1_COLOR_F kc = rgba(1.0f, 0.24f, 0.18f, a * 0.72f);
        line(cx, cy - dr, cx + dr, cy, kc, sc(1.6f));
        line(cx + dr, cy, cx, cy + dr, kc, sc(1.6f));
        line(cx, cy + dr, cx - dr, cy, kc, sc(1.6f));
        line(cx - dr, cy, cx, cy - dr, kc, sc(1.6f));
    }
}

void Renderer::drawKillToast() {
    if (killToastT_ <= 0.01f || killToastMain_.empty()) return;
    const float W = float(width_), H = float(height_);
    const float elapsed = killToastMax_ - killToastT_;
    const float inFrac = clampf(elapsed / 0.14f, 0.0f, 1.0f);
    const float outFrac = clampf(killToastT_ / 0.35f, 0.0f, 1.0f);
    const float alpha = std::min(inFrac, outFrac);
    const float slide = (1.0f - inFrac) * sc(12);
    const float mainW = textWidth(killToastMain_, tfMed_);
    const float subW = textWidth(killToastSub_, tfSmall_);
    const float pw = std::max(sc(210), std::max(mainW, subW) + sc(48));
    const float ph = sc(54);
    const float px = W * 0.5f - pw * 0.5f;
    const float py = H * 0.605f + slide;
    const D2D1_COLOR_F accent = killToastStreak_ >= 2 ? rgba(0.98f, 0.68f, 0.16f, alpha)
                              : killToastHead_        ? rgba(0.96f, 0.24f, 0.18f, alpha)
                                                      : rgba(0.32f, 0.88f, 0.52f, alpha);
    fillRound(px, py, pw, ph, sc(10), rgba(0.04f, 0.05f, 0.07f, 0.78f * alpha));
    strokeRound(px + 0.5f, py + 0.5f, pw - 1, ph - 1, sc(10), rgba(accent.r, accent.g, accent.b, 0.75f * alpha), sc(1.5f));
    fillRound(px + sc(16), py, pw - sc(32), sc(2.5f), sc(1.5f), accent);
    textS(killToastMain_, px, py + sc(5), pw, sc(26), tfMed_, accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    textS(killToastSub_, px, py + sc(30), pw, sc(20), tfSmall_, rgba(0.92f, 0.94f, 0.96f, 0.92f * alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Renderer::drawMedalRibbon() {
    if (medalQueue_.empty()) return;
    const MedalBanner& mb = medalQueue_.front();
    const float W = float(width_);
    const float elapsed = mb.maxTtl - mb.ttl;
    const float inF = clampf(elapsed / 0.16f, 0.0f, 1.0f);
    const float outF = clampf(mb.ttl / 0.35f, 0.0f, 1.0f);
    const float alpha = std::min(inF, outF);
    const float slide = (1.0f - inF) * -sc(18);

    const D2D1_COLOR_F col = mb.kind == MedalKind::TripleKill || mb.kind == MedalKind::Clutch
                                 ? rgba(1.00f, 0.78f, 0.22f, alpha)
                           : mb.kind == MedalKind::Headhunter || mb.kind == MedalKind::FirstBlood
                                 ? rgba(1.00f, 0.34f, 0.24f, alpha)
                                 : rgba(0.32f, 0.88f, 1.00f, alpha);
    const float pw = sc(292), ph = sc(58);
    const float px = W * 0.5f - pw * 0.5f;
    const float py = sc(150) + slide;

    fillRound(px, py, pw, ph, sc(10), rgba(0.025f, 0.032f, 0.046f, 0.86f * alpha));
    strokeRound(px + 0.5f, py + 0.5f, pw - 1, ph - 1, sc(10), rgba(col.r, col.g, col.b, 0.82f * alpha), sc(1.6f));
    // Metallic ribbon chevron insignia on the left
    const float ix = px + sc(26), iy = py + ph * 0.5f;
    fillCircle(ix, iy, sc(15), rgba(col.r, col.g, col.b, 0.22f * alpha));
    brush_->SetColor(col);
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ix, iy), sc(13), sc(13)), brush_, sc(1.8f));
    line(ix - sc(6), iy - sc(2), ix, iy - sc(7), col, sc(2.2f));
    line(ix + sc(6), iy - sc(2), ix, iy - sc(7), col, sc(2.2f));
    line(ix - sc(6), iy + sc(4), ix, iy - sc(1), col, sc(2.2f));
    line(ix + sc(6), iy + sc(4), ix, iy - sc(1), col, sc(2.2f));

    textS(mb.name, px + sc(50), py + sc(7), pw - sc(118), sc(24), tfMed_, col);
    text(mb.desc, px + sc(50), py + sc(32), pw - sc(60), sc(18), tfTiny_, rgba(0.84f, 0.88f, 0.92f, 0.90f * alpha));

    char xpb[24];
    std::snprintf(xpb, sizeof(xpb), "+%d XP", mb.xp);
    textS(xpb, px + pw - sc(82), py + sc(9), sc(70), sc(20), tfSmall_, rgba(0.45f, 1.0f, 0.58f, alpha), DWRITE_TEXT_ALIGNMENT_TRAILING);
}

void Renderer::drawDeathReport(const GameState& s, const Player& local, float barTopY) {
    const Player::DeathReport& dr = local.deathReport;
    if (!dr.valid || dr.reportT <= 0.0f) return;
    const float W = float(width_);
    const float cw = sc(580), ch = sc(126);
    const float cx = W * 0.5f - cw * 0.5f;
    const float cy = barTopY - ch - sc(12);

    // Floating live KILLCAM badge above the card while the killcam camera is actively tracking the killer.
    if (dr.killcamT > 0.0f) {
        const float kw = sc(240), kh = sc(24);
        const float kx = W * 0.5f - kw * 0.5f;
        const float ky = cy - kh - sc(8);
        fillRound(kx, ky, kw, kh, sc(12), rgba(0.06f, 0.04f, 0.05f, 0.84f));
        strokeRound(kx + 0.5f, ky + 0.5f, kw - 1, kh - 1, sc(12), rgba(0.95f, 0.25f, 0.20f, 0.75f));
        const float pulse = 0.55f + 0.45f * std::sin(frameTime_ * 8.0f);
        fillCircle(kx + sc(16), ky + kh * 0.5f, sc(4.0f), rgba(1.0f, 0.22f, 0.18f, pulse));
        bool hasMate = false;
        for (const Player& o : s.players) {
            if (o.alive && o.id != local.id) { hasMate = true; break; }
        }
        char kcBuf[64];
        if (hasMate) std::snprintf(kcBuf, sizeof(kcBuf), "KILLCAM  \xC2\xB7  %.1fs  \xC2\xB7  LMB Skip", dr.killcamT);
        else std::snprintf(kcBuf, sizeof(kcBuf), "KILLCAM  \xC2\xB7  %.1fs", dr.killcamT);
        text(kcBuf, kx + sc(22), ky, kw - sc(26), kh, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        const float f = clampf(dr.killcamT / std::max(0.1f, dr.killcamMax), 0.0f, 1.0f);
        fillRound(kx + sc(14), ky + kh - sc(3), (kw - sc(28)) * f, sc(2), sc(1), kRed);
    }

    glass(cx, cy, cw, ch, sc(12), 0.84f);
    const D2D1_COLOR_F accent = dr.headshot ? kRed : (dr.killerId >= 0 ? teamColor(dr.killerTeam) : kRed);
    fillRound(cx + sc(14), cy, cw - sc(28), sc(3), sc(1.5f), accent);

    // Row 1: Killer + Weapon + Distance + optional Headshot pill + Killer HP remaining.
    const float pad = sc(18);
    char hdr[128];
    if (dr.killerId >= 0) {
        const WeaponSpec& ws = getWeaponSpec(dr.weapon);
        const char* wName = (dr.weapon != WeaponId::None && ws.name) ? ws.name : "Weapon";
        std::snprintf(hdr, sizeof(hdr), "ELIMINATED BY  %s   \xC2\xB7   %s   \xC2\xB7   %.0f m", dr.killerName.c_str(), wName, dr.distanceM);
    } else {
        std::snprintf(hdr, sizeof(hdr), "ELIMINATED BY  %s", dr.killerName.c_str());
    }
    textS(hdr, cx + pad, cy + sc(10), cw - sc(160), sc(28), tfMed_, accent);

    if (dr.headshot) {
        const float bw = sc(76), bh = sc(20);
        const float bx = cx + cw - sc(136) - bw;
        fillRound(bx, cy + sc(14), bw, bh, sc(5), rgba(0.92f, 0.20f, 0.16f, 0.90f));
        text("HEADSHOT", bx, cy + sc(14), bw, bh, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    if (dr.killerId >= 0) {
        const Player* kl = findPlayer(s, dr.killerId);
        const float hpNow = kl ? (kl->alive ? kl->health : 0.0f) : dr.killerHpLeft;
        const float rx = cx + cw - sc(128);
        if (hpNow > 0.5f) {
            char hpBuf[32];
            std::snprintf(hpBuf, sizeof(hpBuf), "%.0f HP LEFT", std::ceil(hpNow));
            text(hpBuf, rx, cy + sc(8), sc(110), sc(20), tfSmall_, kAmber, DWRITE_TEXT_ALIGNMENT_TRAILING);
            const float bw = sc(102), by = cy + sc(31);
            fillRound(cx + cw - pad - bw, by, bw, sc(5), sc(2.5f), rgba(1, 1, 1, 0.14f));
            fillRound(cx + cw - pad - bw, by, bw * clampf(hpNow / 100.0f, 0.0f, 1.0f), sc(5), sc(2.5f), kAmber);
        } else {
            text("ELIMINATED", rx, cy + sc(13), sc(110), sc(22), tfSmall_, kGreen, DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
    }

    fillRect(cx + pad, cy + sc(45), cw - pad * 2.0f, 1.0f, rgba(1, 1, 1, 0.10f));

    // Helper to format itemized HitGroup breakdown: Head / Chest / Stomach / Legs / Blast.
    auto fmtBreakdown = [](const Player::HitBreakdown arr[5], int& outTotalHits, int& outTotalDmg) -> std::string {
        static const int kOrder[5] = {HitHead, HitChest, HitStomach, HitLegs, HitNone};
        static const char* kNames[5] = {"Blast", "Head", "Chest", "Stomach", "Legs"};
        outTotalHits = 0;
        float dmgSum = 0.0f;
        std::string out;
        for (int idx : kOrder) {
            if (arr[idx].hits <= 0) continue;
            outTotalHits += arr[idx].hits;
            dmgSum += arr[idx].dmg;
            char seg[48];
            std::snprintf(seg, sizeof(seg), "%s \xC3\x97%d (%.0f)", kNames[idx], arr[idx].hits, std::round(arr[idx].dmg));
            if (!out.empty()) out += "   \xC2\xB7   ";
            out += seg;
        }
        outTotalDmg = static_cast<int>(std::lround(dmgSum));
        return out;
    };

    int tHits = 0, tDmg = 0;
    const std::string takenStr = fmtBreakdown(dr.taken, tHits, tDmg);
    char takenLbl[48];
    std::snprintf(takenLbl, sizeof(takenLbl), "TAKEN  %d DMG", tDmg);
    text(takenLbl, cx + pad, cy + sc(54), sc(130), sc(24), tfSmall_, kRed);
    text(takenStr.empty() ? "Fatal hit" : takenStr, cx + pad + sc(134), cy + sc(54), cw - pad * 2.0f - sc(134), sc(24), tfSmall_, kWhite);

    int dHits = 0, dDmg = 0;
    const std::string dealtStr = fmtBreakdown(dr.dealt, dHits, dDmg);
    char dealtLbl[48];
    std::snprintf(dealtLbl, sizeof(dealtLbl), "DEALT  %d DMG", dDmg);
    text(dealtLbl, cx + pad, cy + sc(84), sc(130), sc(24), tfSmall_, dHits > 0 ? kGreen : kDim);
    text(dealtStr.empty() ? "No return hits on killer" : dealtStr, cx + pad + sc(134), cy + sc(84), cw - pad * 2.0f - sc(134), sc(24), tfSmall_,
         dHits > 0 ? kWhite : kFaintHud);
}

void Renderer::drawDamageIndicators(const Player& p) {
    if (dmgArcs_.empty()) return;
    const float cx = width_ * 0.5f, cy = height_ * 0.5f;
    const float rad = std::min(width_, height_) * 0.19f;
    for (const DamageArc& da : dmgArcs_) {
        if (!da.hasSource || da.ttl <= 0.0f) continue;
        Vec3 to = da.sourcePos - p.pos;
        if (std::hypot(to.x, to.z) < 0.05f) continue;
        float worldAng = std::atan2(to.x, to.z);
        float rel = wrapAngle(worldAng - camYawRender_); // 0 = ahead (top of screen), +pi/2 = right
        float a = clampf(da.ttl / da.maxTtl, 0.0f, 1.0f);
        a = a * a * 0.85f;
        float sx = std::sin(rel), sy = -std::cos(rel);
        float tx = -sy, ty = sx; // tangent perpendicular to radial
        const float tipR = rad + sc(16.0f);
        const float baseR = rad - sc(4.0f);
        const float halfW = sc(18.0f);
        D2D1_POINT_2F pTip = D2D1::Point2F(cx + sx * tipR, cy + sy * tipR);
        D2D1_POINT_2F pL = D2D1::Point2F(cx + sx * baseR - tx * halfW, cy + sy * baseR - ty * halfW);
        D2D1_POINT_2F pR = D2D1::Point2F(cx + sx * baseR + tx * halfW, cy + sy * baseR + ty * halfW);
        D2D1_POINT_2F pMid = D2D1::Point2F(cx + sx * (baseR + sc(4.5f)), cy + sy * (baseR + sc(4.5f)));
        ID2D1PathGeometry* geo = nullptr;
        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&geo))) {
            ID2D1GeometrySink* sink = nullptr;
            geo->Open(&sink);
            sink->BeginFigure(pTip, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(pL);
            sink->AddLine(pMid);
            sink->AddLine(pR);
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
            brush_->SetColor(rgba(0.95f, 0.14f, 0.10f, a));
            d2dRt_->FillGeometry(geo, brush_);
            geo->Release();
        }
    }
}

void Renderer::drawScopeOverlay(float alpha, bool redDot) {
    if (alpha <= 0.01f) return;
    float W = float(width_), H = float(height_);
    // CS2-style optical tube parallax sway + dynamic movement inaccuracy crosshair blur.
    const float blur = clampf(scopeMoveBlur_, 0.0f, 1.0f);
    const float swayPxX = scopeSwayX_ * H;
    const float swayPxY = scopeSwayY_ * H;
    float cx = W * 0.5f + swayPxX * 0.35f;
    float cy = H * 0.5f + swayPxY * 0.35f;
    float tubeX = W * 0.5f + swayPxX;
    float tubeY = H * 0.5f + swayPxY;
    float r = H * 0.46f;
    float diag = std::sqrt(W * W + H * H);
    brush_->SetColor(rgba(0, 0, 0, alpha));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(tubeX, tubeY), r + diag * 0.5f, r + diag * 0.5f), brush_, diag);
    // Soft optical shadow ring + subtle coated-lens chromatic rim when moving fast.
    if (blur > 0.04f) {
        brush_->SetColor(rgba(0.08f, 0.14f, 0.24f, 0.22f * blur * alpha));
        d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(tubeX - swayPxX * 0.18f, tubeY), r - sc(2), r - sc(2)), brush_, sc(5.0f + blur * 4.0f));
    }
    brush_->SetColor(rgba(0, 0, 0, (0.55f + 0.18f * blur) * alpha));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(tubeX, tubeY), r + sc(3), r + sc(3)), brush_, sc(8.0f + blur * 10.0f));
    // Crosshair with a gap at the middle; blurs smoothly into soft multi-pass bands while moving/jumping,
    // snapping razor-sharp the instant counter-strafing restores 100% sniper accuracy.
    float gap = sc(scopeZoom_ >= 2 ? 3.5f : 7.0f);
    float baseTh = std::max(1.0f, sc(1.15f));
    auto drawCrossPass = [&](float thickness, float op) {
        D2D1_COLOR_F hair = rgba(0, 0, 0, op * alpha);
        fillRect(0, cy - thickness * 0.5f, cx - gap, thickness, hair);
        fillRect(cx + gap, cy - thickness * 0.5f, W - (cx + gap), thickness, hair);
        fillRect(cx - thickness * 0.5f, 0, thickness, cy - gap, hair);
        fillRect(cx - thickness * 0.5f, cy + gap, thickness, H - (cy + gap), hair);
    };
    if (blur > 0.025f) {
        drawCrossPass(baseTh + sc(blur * 9.0f), 0.14f * blur);
        drawCrossPass(baseTh + sc(blur * 5.0f), 0.24f * blur);
        drawCrossPass(baseTh + sc(blur * 2.2f), lerpf(0.92f, 0.42f, blur));
    } else {
        drawCrossPass(baseTh, 1.0f);
    }
    // Illuminated center dot (Green or Red per gun selection) right inside the scope crosshair gap.
    const float u = std::max(1.0f, H / 900.0f);
    const float dotSpread = 1.0f + blur * 1.15f;
    const D2D1_COLOR_F glow = redDot ? rgba(1.0f, 0.12f, 0.06f, (0.24f + 0.10f * blur) * alpha)
                                     : rgba(0.16f, 1.0f, 0.30f, (0.24f + 0.10f * blur) * alpha);
    const D2D1_COLOR_F mid = redDot ? rgba(1.0f, 0.16f, 0.08f, lerpf(0.95f, 0.58f, blur) * alpha)
                                    : rgba(0.22f, 1.0f, 0.36f, lerpf(0.95f, 0.58f, blur) * alpha);
    const D2D1_COLOR_F core = redDot ? rgba(1.0f, 0.78f, 0.68f, lerpf(1.0f, 0.65f, blur) * alpha)
                                     : rgba(0.78f, 1.0f, 0.82f, lerpf(1.0f, 0.65f, blur) * alpha);
    fillCircle(cx, cy, 4.2f * u * dotSpread, glow);
    fillCircle(cx, cy, 2.0f * u * (1.0f + blur * 0.45f), mid);
    fillCircle(cx, cy, 0.9f * u, core);
    if (scopeZoom_ >= 2) {
        float dot = std::max(2.0f, sc(2.0f + blur * 2.4f));
        D2D1_COLOR_F dotHair = rgba(0, 0, 0, lerpf(1.0f, 0.48f, blur) * alpha);
        for (int i = 1; i <= 4; ++i) {
            float d = gap + sc(18.0f) * static_cast<float>(i);
            fillRect(cx - d - dot * 0.5f, cy - dot * 0.5f, dot, dot, dotHair);
            fillRect(cx + d - dot * 0.5f, cy - dot * 0.5f, dot, dot, dotHair);
            fillRect(cx - dot * 0.5f, cy - d - dot * 0.5f, dot, dot, dotHair);
            fillRect(cx - dot * 0.5f, cy + d - dot * 0.5f, dot, dot, dotHair);
        }
    }
}

void Renderer::drawRedDotScopeOverlay(float alpha, bool redDot) {
    if (alpha <= 0.01f) return;
    float W = float(width_), H = float(height_);
    float cx = W * 0.5f, cy = H * 0.5f;
    float r = H * 0.43f;
    float diag = std::sqrt(W * W + H * H);
    // Everything outside the eyepiece is the dark scope body.
    brush_->SetColor(rgba(0, 0, 0, alpha));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + diag * 0.5f, r + diag * 0.5f), brush_, diag);
    // Soft shading toward the rim of the lens, and a faint coated-glass tint.
    brush_->SetColor(rgba(0, 0, 0, 0.55f * alpha));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - sc(3), r - sc(3)), brush_, sc(8));
    brush_->SetColor(rgba(0, 0, 0, 0.22f * alpha));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - sc(16), r - sc(16)), brush_, sc(20));
    fillCircle(cx, cy, r, rgba(0.30f, 0.50f, 0.58f, 0.05f * alpha));
    // Illuminated green or red dot with a little bloom.
    float u = std::max(1.0f, H / 900.0f); // keep the dot readable at any window size
    const D2D1_COLOR_F g1 = redDot ? rgba(1.0f, 0.12f, 0.06f, 0.18f * alpha) : rgba(0.16f, 1.0f, 0.30f, 0.18f * alpha);
    const D2D1_COLOR_F g2 = redDot ? rgba(1.0f, 0.12f, 0.06f, 0.35f * alpha) : rgba(0.20f, 1.0f, 0.34f, 0.35f * alpha);
    const D2D1_COLOR_F d0 = redDot ? rgba(1.0f, 0.10f, 0.05f, 0.95f * alpha) : rgba(0.24f, 1.0f, 0.38f, 0.95f * alpha);
    const D2D1_COLOR_F dc = redDot ? rgba(1.0f, 0.70f, 0.60f, alpha) : rgba(0.75f, 1.0f, 0.80f, alpha);
    fillCircle(cx, cy, 11.0f * u, g1);
    fillCircle(cx, cy, 6.5f * u, g2);
    fillCircle(cx, cy, 4.0f * u, d0);
    fillCircle(cx, cy, 1.7f * u, dc);
}

// A holographic sight's reticle (the Tactical M4, the Fennec): a green or red ring with a dot in the middle, seen through
// the sight's window. drawGreenDot put it where the sight points (at infinity, so it stays on target wherever the eye is
// behind the window) and how much of it the window shows.
void Renderer::drawHoloReticle(bool redDot) {
    const float cx = holoPx_[0], cy = holoPx_[1], a = holoPx_[2];
    const float u = std::max(1.0f, float(height_) / 900.0f);
    const float ring = std::min(21.0f * u, std::max(6.0f * u, holoPx_[3] * 0.62f));
    const D2D1_COLOR_F glow = redDot ? rgba(1.0f, 0.10f, 0.05f, 0.16f * a) : rgba(0.14f, 1.0f, 0.28f, 0.16f * a);
    const D2D1_COLOR_F mainCol = redDot ? rgba(1.0f, 0.16f, 0.08f, 0.92f * a) : rgba(0.22f, 1.0f, 0.36f, 0.92f * a);
    const D2D1_COLOR_F core = redDot ? rgba(1.0f, 0.75f, 0.65f, a) : rgba(0.78f, 1.0f, 0.82f, a);
    brush_->SetColor(glow);
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ring, ring), brush_, 4.5f * u);
    brush_->SetColor(mainCol);
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ring, ring), brush_, 1.6f * u);
    // Four short ticks on the ring (top, bottom, left, right) and the 1 MOA dot with a little bloom.
    for (int k = 0; k < 4; ++k) {
        const float dx = k == 0 ? 1.0f : k == 1 ? -1.0f : 0.0f, dy = k == 2 ? 1.0f : k == 3 ? -1.0f : 0.0f;
        d2dRt_->DrawLine(D2D1::Point2F(cx + dx * ring, cy + dy * ring), D2D1::Point2F(cx + dx * (ring + 3.5f * u), cy + dy * (ring + 3.5f * u)),
                         brush_, 1.6f * u);
    }
    fillCircle(cx, cy, 3.6f * u, glow);
    fillCircle(cx, cy, 1.7f * u, mainCol);
    fillCircle(cx, cy, 0.8f * u, core);
}

// Through the ACOG (a 4x TA31-style scope built into the custom AR-15): the zoomed world fills the eyepiece, dimming
// toward its rim, under an illuminated green or red chevron whose tip is the aim point and a bullet-drop ladder below it
// (black stadia lines, narrower for each 100 m from 400 to 800).
void Renderer::drawAcogOverlay(float alpha, bool redDot) {
    // lensPx_ is in the scene's pixels (it also clips the scene); the HUD draws at the window's resolution.
    const float up = float(height_) / float(std::max(1, sceneH_));
    const float cx = lensPx_[0] * up, cy = lensPx_[1] * up, r = lensPx_[2] * up;
    if (alpha <= 0.01f || r < 4.0f) return;
    if (!roundStroke_ && d2dFactory_) {
        const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                            D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        d2dFactory_->CreateStrokeStyle(sp, nullptr, 0, &roundStroke_);
    }
    // The eyepiece's edge: the image falls off into the dark rim of the tube.
    const float ring = 0.0115f * r;
    for (int k = 0; k < 16; ++k) {
        const float f = 1.0f - static_cast<float>(k) / 16.0f;
        brush_->SetColor(rgba(0.0f, 0.0f, 0.0f, 0.50f * f * f * f * alpha));
        const float rr = r - ring * (static_cast<float>(k) + 0.5f);
        d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rr, rr), brush_, ring * 1.05f);
    }
    brush_->SetColor(rgba(0.0f, 0.0f, 0.0f, 0.85f * alpha));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + 0.01f * r, r + 0.01f * r), brush_, 0.03f * r);
    fillCircle(cx, cy, r, rgba(0.35f, 0.45f, 0.40f, 0.035f * alpha)); // the coated glass's faint tint

    // Reticle at the aim point (screen centre: where the shots go).
    const float ax = width_ * 0.5f, ay = height_ * 0.5f;
    const float thin = std::max(1.0f, 0.0042f * r);
    const D2D1_COLOR_F ink = rgba(0.02f, 0.02f, 0.02f, 0.92f * alpha);
    line(ax, ay + 0.065f * r, ax, ay + 0.52f * r, ink, thin);
    const float ys[5] = {0.15f, 0.23f, 0.31f, 0.39f, 0.47f}, hw[5] = {0.072f, 0.058f, 0.047f, 0.038f, 0.031f};
    for (int i = 0; i < 5; ++i) line(ax - hw[i] * r, ay + ys[i] * r, ax + hw[i] * r, ay + ys[i] * r, ink, thin);
    const float cw = 0.052f * r, ch = 0.048f * r, th = std::max(1.6f, 0.0115f * r);
    auto chevron = [&](float width, D2D1_COLOR_F c) {
        brush_->SetColor(c);
        d2dRt_->DrawLine(D2D1::Point2F(ax - cw, ay + ch), D2D1::Point2F(ax, ay), brush_, width, roundStroke_);
        d2dRt_->DrawLine(D2D1::Point2F(ax, ay), D2D1::Point2F(ax + cw, ay + ch), brush_, width, roundStroke_);
    };
    chevron(th * 3.4f, redDot ? rgba(1.0f, 0.12f, 0.05f, 0.14f * alpha) : rgba(0.14f, 1.0f, 0.28f, 0.14f * alpha));
    chevron(th * 2.0f, redDot ? rgba(1.0f, 0.14f, 0.06f, 0.30f * alpha) : rgba(0.18f, 1.0f, 0.32f, 0.30f * alpha));
    chevron(th, redDot ? rgba(1.0f, 0.20f, 0.09f, 0.96f * alpha) : rgba(0.24f, 1.0f, 0.38f, 0.96f * alpha));
    chevron(th * 0.38f, redDot ? rgba(1.0f, 0.72f, 0.58f, 0.90f * alpha) : rgba(0.78f, 1.0f, 0.82f, 0.90f * alpha));
}

void Renderer::drawFiringRangeHud(const GameState& s) {
    const float W = float(width_);
    // Top center compact range header pill below the compass
    {
        const float pw = sc(460), ph = sc(30);
        const float px = W * 0.5f - pw * 0.5f, py = sc(46);
        glass(px, py, pw, ph, sc(8), 0.72f);
        textS("TACTICAL FIRING RANGE  \xC2\xB7  [B] GUNSMITH  \xC2\xB7  [K] SUPP  \xC2\xB7  [U] OPTIC",
              px, py, pw, ph, tfSmall_, kAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    // Left-side ballistic telemetry panel tucked cleanly below the minimap radar & callout pill
    {
        const auto& rs = s.rangeStats;
        const float px = sc(16), py = sc(354), pw = sc(284), ph = sc(164);
        glass(px, py, pw, ph, sc(10), 0.76f);
        strokeRound(px + 0.5f, py + 0.5f, pw - 1, ph - 1, sc(10), rgba(0.95f, 0.62f, 0.15f, 0.35f));
        float y = py + sc(10);
        const float x = px + sc(14), rw = pw - sc(28);
        text("BALLISTIC TELEMETRY", x, y, rw, sc(18), tfSmall_, kAccent);
        y += sc(24);

        char buf[96];
        auto row = [&](const char* lbl, const char* val, D2D1_COLOR_F col) {
            text(lbl, x, y, sc(88), sc(20), tfSmall_, kDim);
            text(val, x + sc(84), y, rw - sc(84), sc(20), tfSmall_, col, DWRITE_TEXT_ALIGNMENT_TRAILING);
            y += sc(24);
        };
        if (rs.lastDmg > 0.0f) {
            std::snprintf(buf, sizeof(buf), "%.0f DMG%s \xC2\xB7 %.0fm", rs.lastDmg, rs.lastHeadshot ? " HEAD" : "", rs.lastDistM);
            row("LAST HIT", buf, rs.lastHeadshot ? rgba(1.0f, 0.78f, 0.25f) : kWhite);
        } else {
            row("LAST HIT", "--", kFaintHud);
        }
        std::snprintf(buf, sizeof(buf), "%.0f / sec", rs.dps);
        row("LIVE DPS", buf, rs.dps > 1.0f ? kGreen : kWhite);
        const float acc = rs.shotsFired > 0 ? (100.0f * float(rs.shotsHit) / float(rs.shotsFired)) : 0.0f;
        std::snprintf(buf, sizeof(buf), "%.0f%%  (%d/%d)", acc, rs.shotsHit, rs.shotsFired);
        row("ACCURACY", buf, kWhite);
        std::snprintf(buf, sizeof(buf), "%d KILLS  \xC2\xB7  %d HS", rs.kills, rs.headshots);
        row("TARGETS", buf, kCyan);

        y += sc(4);
        text("10m \xC2\xB7 25m \xC2\xB7 45m Lanes \xC2\xB7 Infinite Reserve", x, y, rw, sc(18), tfTiny_, kFaintHud);
    }
}

void Renderer::drawTopBar(const GameState& s) {
    float W = float(width_);
    float cx = W * 0.5f;
    float y = sc(44);
    float tw = sc(104), th = sc(52);
    fillRect(cx - tw * 0.5f, y, tw, th, kPanel);
    bool planted = s.bomb.state == BombState::Planted && s.phase == Phase::Live;
    if (planted) {
        float pulse = 0.6f + 0.4f * std::sin(s.time * 8.0f);
        fillCircle(cx, y + th * 0.5f, sc(17), rgba(0.85f * pulse + 0.15f, 0.12f, 0.08f, 0.95f));
        text("C4", cx - tw * 0.5f, y, tw, th, tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float t = (s.phase == Phase::Post || s.phase == Phase::MatchOver) ? 0.0f : s.phaseTime;
        D2D1_COLOR_F c = (s.phase == Phase::Live && t <= 10.0f) ? kRed : (s.phase == Phase::Freeze ? kAccent : kWhite);
        text(fmtTime(t), cx - tw * 0.5f, y, tw, th, tfLarge_, c, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    float sw = sc(64);
    fillRect(cx - tw * 0.5f - sw - sc(2), y, sw, th, rgba(0.10f, 0.18f, 0.32f, 0.85f));
    text(std::to_string(s.scoreCT), cx - tw * 0.5f - sw - sc(2), y, sw, th, tfLarge_, kCTColor, DWRITE_TEXT_ALIGNMENT_CENTER);
    fillRect(cx + tw * 0.5f + sc(2), y, sw, th, rgba(0.32f, 0.22f, 0.08f, 0.85f));
    text(std::to_string(s.scoreT), cx + tw * 0.5f + sc(2), y, sw, th, tfLarge_, kTColor, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Alive indicators: CT on the left, T on the right.
    float box = sc(22), gapPx = sc(4);
    int ctIdx = 0, tIdx = 0;
    for (const Player& p : s.players) {
        D2D1_COLOR_F c = teamColor(p.team);
        if (!p.alive) c = rgba(0.2f, 0.2f, 0.2f, 0.8f);
        float bx;
        if (p.team == Team::CT) {
            bx = cx - tw * 0.5f - sw - sc(10) - (ctIdx + 1) * (box + gapPx);
            ++ctIdx;
        } else {
            bx = cx + tw * 0.5f + sw + sc(10) + tIdx * (box + gapPx);
            ++tIdx;
        }
        fillRect(bx, y + sc(6), box, th - sc(12), rgba(0, 0, 0, 0.45f));
        fillRect(bx + sc(2), y + sc(8), box - sc(4), th - sc(16), c);
    }
    const std::string lbKey = activeBinds_ ? keyName(activeBinds_->key(BindAction::Scoreboard)) : "TAB";
    char buf[96];
    std::snprintf(buf, sizeof(buf), "ROUND %d  \xC2\xB7  FIRST TO %d  \xC2\xB7  %s: LEADERBOARD", s.round, s.roundsToWin, lbKey.c_str());
    textS(buf, cx - sc(260), y + th + sc(2), sc(520), sc(22), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Renderer::drawKillFeed(const GameState& s, int localId) {
    const Player* local = findPlayer(s, localId);
    float right = float(width_) - sc(16);
    float y = sc(28);
    float rowH = sc(30);
    for (const KillFeedItem& k : s.killFeed) {
        std::string weapon = k.weapon == WeaponId::None ? std::string("powered down") : std::string(getWeaponSpec(k.weapon).name);
        float wv = textWidth(k.victim, tfBody_);
        float ww = textWidth(weapon, tfSmall_);
        float hs = k.headshot ? textWidth("HS", tfSmall_) + sc(14) : 0.0f;
        float wa = k.attacker.empty() ? 0.0f : textWidth(k.attacker, tfBody_);
        float pad = sc(10);
        float total = wa + ww + wv + pad * 4 + (k.attacker.empty() ? 0 : pad) + (hs > 0 ? hs + sc(6) : 0.0f);
        float x = right - total;
        bool involved = local && (k.attacker == local->name || k.victim == local->name);
        fillRound(x, y, total, rowH, sc(6), rgba(0.05f, 0.06f, 0.08f, 0.72f));
        strokeRound(x + 0.5f, y + 0.5f, total - 1, rowH - 1, sc(6), involved ? kAmber : kEdge, involved ? sc(1.5f) : 1.0f);
        float cx = x + pad;
        if (!k.attacker.empty()) {
            text(k.attacker, cx, y, wa + 2, rowH, tfBody_, teamColor(k.attackerTeam));
            cx += wa + pad;
        }
        text(weapon, cx, y, ww + 2, rowH, tfSmall_, kDim);
        cx += ww + pad;
        if (hs > 0) {
            fillRound(cx - sc(4), y + sc(5), hs, rowH - sc(10), sc(4), rgba(0.92f, 0.25f, 0.20f, 0.30f));
            text("HS", cx - sc(4), y + sc(5), hs, rowH - sc(10), tfSmall_, rgba(1.0f, 0.55f, 0.5f), DWRITE_TEXT_ALIGNMENT_CENTER);
            cx += hs + sc(6);
        }
        text(k.victim, cx, y, wv + 2, rowH, tfBody_, teamColor(k.victimTeam));
        y += rowH + sc(5);
    }
}

void Renderer::drawRadar(const GameState& s, const Player* viewer, int localId, bool showAllTeams,
                         const Vec3* freeCamPos, float freeCamYaw) {
    const GameMap& map = getGameMap();
    // The frame fits the map's shape (a wide map gets a wide, short radar), inside a rounded glass box.
    const float size = sc(280), pad = sc(8);
    const float aspect = map.depth / std::max(1.0f, map.width);
    const float boxW = size, boxH = std::clamp(size * aspect, sc(110), size);
    float x0 = sc(16), y0 = sc(16);
    glass(x0 - pad, y0 - pad, boxW + pad * 2, boxH + pad * 2, sc(12), 0.70f);
    float k = std::min(boxW / std::max(1.0f, map.width), boxH / std::max(1.0f, map.depth));
    float ox = x0 + (boxW - map.width * k) * 0.5f;
    float oy = y0 + (boxH - map.depth * k) * 0.5f;
    auto rx = [&](float x) { return ox + x * k; };
    auto ry = [&](float z) { return oy + (map.depth - z) * k; };

    fillRect(rx(0), ry(map.depth), map.width * k, map.depth * k, rgba(0.36f, 0.33f, 0.27f, 0.72f));
    for (const auto& r : map.ramps) fillRect(rx(r.minX), ry(r.maxZ), (r.maxX - r.minX) * k, (r.maxZ - r.minZ) * k, rgba(0.42f, 0.39f, 0.32f, 0.8f));
    for (const auto& b : map.boxes) {
        D2D1_COLOR_F c;
        if (b.kind == BoxKind::Platform) c = rgba(0.47f, 0.44f, 0.36f, 0.85f);
        else if (b.kind == BoxKind::Crate) c = rgba(0.20f, 0.18f, 0.15f, 0.9f);
        else if (b.minY > 0.5f) continue;
        else if (b.maxY < 1.5f) c = rgba(0.22f, 0.21f, 0.19f, 0.9f);
        else c = rgba(0.07f, 0.07f, 0.08f, 0.95f);
        fillRect(rx(b.minX), ry(b.maxZ), (b.maxX - b.minX) * k, (b.maxZ - b.minZ) * k, c);
    }
    if (s.mode == GameMode::Versus && s.versus.objective == Objective::Flag) { // the two bases and flags
        for (int side = 0; side < 2; ++side) {
            const D2D1_COLOR_F c = teamColor(side == 0 ? Team::T : Team::CT);
            const TeamFlag& f = s.versus.flags[side];
            fillCircle(rx(f.home.x), ry(f.home.z), sc(7), rgba(c.r, c.g, c.b, 0.30f));
            fillCircle(rx(f.pos.x), ry(f.pos.z), sc(6), rgba(0, 0, 0, 0.8f));
            fillCircle(rx(f.pos.x), ry(f.pos.z), sc(5), c);
        }
    }
    if (s.mode == GameMode::Versus && s.versus.objective == Objective::Domination) {
        for (int zi = 0; zi < 3; ++zi) {
            const DomZone& z = s.versus.domZones[zi];
            const D2D1_COLOR_F c = z.contested ? kRed : (z.owner == 0 ? teamColor(Team::T) : (z.owner == 1 ? teamColor(Team::CT) : rgba(0.86f, 0.88f, 0.92f)));
            const float zx = rx(z.pos.x), zy = ry(z.pos.z);
            fillCircle(zx, zy, std::max(sc(9), z.radius * k), rgba(c.r, c.g, c.b, 0.24f));
            brush_->SetColor(c);
            d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(zx, zy), std::max(sc(9), z.radius * k), std::max(sc(9), z.radius * k)), brush_, sc(1.6f));
            const std::string lbl(1, z.label);
            textS(lbl, zx - sc(10), zy - sc(9), sc(20), sc(18), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
    for (const auto& site : map.sites) {
        if (s.mode == GameMode::Versus && s.versus.objective != Objective::Bomb) break;
        std::string lbl(1, site.label);
        text(lbl, rx(site.x) - sc(20), ry(site.z) - sc(20), sc(40), sc(40), tfLarge_, rgba(0.95f, 0.45f, 0.25f, 0.75f),
             DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    const Player* local = findPlayer(s, localId);
    Team myTeam = local ? local->team : (viewer ? viewer->team : Team::T);
    const float myUav = showAllTeams ? 0.0f : s.uavTimer[myTeam == Team::T ? 0 : 1];
    // Active Recon UAV sweep ring & Supply / Artillery markers on minimap!
    if (myUav > 0.0f) {
        const float rcx = x0 + boxW * 0.5f, rcy = y0 + boxH * 0.5f;
        const float sweepR = std::min(boxW, boxH) * 0.46f;
        const float ang = s.uavSweepPhase[myTeam == Team::T ? 0 : 1];
        brush_->SetColor(rgba(0.24f, 0.94f, 0.58f, 0.24f));
        d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rcx, rcy), sweepR, sweepR), brush_, sc(1.4f));
        line(rcx, rcy, rcx + std::cos(ang) * sweepR, rcy + std::sin(ang) * sweepR, rgba(0.28f, 1.0f, 0.62f, 0.65f), sc(2.0f));
        char ubuf[24];
        std::snprintf(ubuf, sizeof(ubuf), "UAV %.0fs", std::ceil(myUav));
        const float uw = sc(64), uh = sc(18);
        fillRound(x0 + boxW - uw - sc(4), y0 + sc(4), uw, uh, sc(4), rgba(0.05f, 0.20f, 0.12f, 0.88f));
        strokeRound(x0 + boxW - uw - sc(4), y0 + sc(4), uw, uh, sc(4), rgba(0.28f, 0.96f, 0.58f, 0.80f));
        text(ubuf, x0 + boxW - uw - sc(4), y0 + sc(4), uw, uh, tfTiny_, rgba(0.45f, 1.0f, 0.72f), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    for (const auto& cr : s.supplyCrates) {
        if (cr.opened || (!showAllTeams && cr.team != myTeam)) continue;
        fillRect(rx(cr.pos.x) - sc(4), ry(cr.pos.z) - sc(4), sc(8), sc(8), rgba(0.28f, 0.96f, 0.46f, 0.95f));
    }
    for (const auto& as : s.artilleryStrikes) {
        const float ar = std::max(sc(9), 7.5f * k);
        brush_->SetColor(rgba(1.0f, 0.24f, 0.16f, 0.75f));
        d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rx(as.target.x), ry(as.target.z)), ar, ar), brush_, sc(1.8f));
    }
    // Bomb
    const BombInfo& bomb = s.bomb;
    bool showBomb = bomb.state == BombState::Planted || (bomb.state == BombState::Dropped && (showAllTeams || myTeam == Team::T));
    if (showBomb) {
        float bx = rx(bomb.pos.x), by = ry(bomb.pos.z);
        float pulse = bomb.state == BombState::Planted ? 0.5f + 0.5f * std::sin(s.time * 8.0f) : 1.0f;
        fillRect(bx - sc(6), by - sc(5), sc(12), sc(10), rgba(0.9f, 0.25f * pulse, 0.1f, 1));
    }
    for (const Player& p : s.players) {
        if (!p.alive) {
            if (showAllTeams || p.team == myTeam) {
                float px = rx(p.pos.x), py = ry(p.pos.z);
                const D2D1_COLOR_F dc = showAllTeams ? rgba(teamColor(p.team).r, teamColor(p.team).g, teamColor(p.team).b, 0.45f)
                                                     : rgba(0.8f, 0.2f, 0.2f, 0.8f);
                line(px - sc(3.5f), py - sc(3.5f), px + sc(3.5f), py + sc(3.5f), dc, sc(1.6f));
                line(px - sc(3.5f), py + sc(3.5f), px + sc(3.5f), py - sc(3.5f), dc, sc(1.6f));
            }
            continue;
        }
        bool friendly = p.team == myTeam;
        if (!showAllTeams && !friendly && p.spottedTimer <= 0.0f && myUav <= 0.0f) continue;
        float px = rx(p.pos.x), py = ry(p.pos.z);
        D2D1_COLOR_F c = (showAllTeams || friendly) ? teamColor(p.team) : kRed;
        bool isViewer = !freeCamPos && viewer && p.id == viewer->id;
        float r = isViewer ? sc(6) : sc(4.8f);
        Vec3 d = anglesToDir(p.yaw, 0.0f);
        if (showAllTeams || friendly) line(px, py, px + d.x * sc(12), py - d.z * sc(12), rgba(c.r, c.g, c.b, 0.9f), sc(1.8f));
        if (showAllTeams && p.bot.stuckTimer > 1.2f) {
            const float sp = 0.55f + 0.45f * std::sin(frameTime_ * 10.0f);
            brush_->SetColor(rgba(1.0f, 0.22f, 0.18f, sp));
            d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), r + sc(4.5f), r + sc(4.5f)), brush_, sc(2.0f));
        }
        fillCircle(px, py, r + 1.5f, rgba(0, 0, 0, 0.8f));
        fillCircle(px, py, r, isViewer ? kWhite : c);
        if (isViewer && showAllTeams) {
            brush_->SetColor(kWhite);
            d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), r + sc(3.0f), r + sc(3.0f)), brush_, sc(1.5f));
        }
        if ((showAllTeams || (friendly && myTeam == Team::T)) && bomb.state == BombState::Carried && bomb.carrierId == p.id) {
            brush_->SetColor(rgba(0.95f, 0.3f, 0.1f, 1));
            d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), r + sc(3), r + sc(3)), brush_, sc(2));
        }
    }
    if (freeCamPos) {
        const float cx = rx(freeCamPos->x), cy = ry(freeCamPos->z);
        const Vec3 fd = anglesToDir(freeCamYaw, 0.0f);
        const Vec3 fl = anglesToDir(freeCamYaw - 0.55f, 0.0f);
        const Vec3 fr = anglesToDir(freeCamYaw + 0.55f, 0.0f);
        line(cx, cy, cx + fl.x * sc(18), cy - fl.z * sc(18), rgba(0.30f, 0.90f, 1.0f, 0.72f), sc(1.4f));
        line(cx, cy, cx + fr.x * sc(18), cy - fr.z * sc(18), rgba(0.30f, 0.90f, 1.0f, 0.72f), sc(1.4f));
        line(cx, cy, cx + fd.x * sc(14), cy - fd.z * sc(14), kWhite, sc(1.8f));
        fillCircle(cx, cy, sc(4.2f), kCyan);
    }

    // Money (classic rounds only: nothing is bought with the free arsenal or Gun Game) and where the viewer is, under the radar.
    float y = y0 + boxH + pad + sc(10);
    const bool isGunGame = s.mode == GameMode::Versus && s.versus.objective == Objective::GunGame;
    if (local && !s.freeArsenal && !isGunGame) {
        textS(money(local->money), x0, y, sc(200), sc(40), tfLarge_, kGreen);
        if (local->alive && canPlayerBuy(s, *local)) {
            fillRound(x0 + sc(160), y + sc(8), sc(54), sc(26), sc(6), rgba(0.2f, 0.6f, 0.25f, 0.85f));
            text("BUY", x0 + sc(160), y + sc(8), sc(54), sc(26), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        y += sc(40);
    }
    const Vec3 locPos = freeCamPos ? *freeCamPos : (viewer ? viewer->pos : Vec3{});
    std::string place = (freeCamPos || viewer) ? getCalloutAt(map, locPos.x, locPos.z) : std::string();
    if (place == "T Spawn" || place == "CT Spawn") {
        place = std::string(teamName(place[0] == 'T' ? Team::T : Team::CT)) + " Spawn";
    }
    if (!place.empty()) {
        const float pw = textWidth(place, tfBody_) + sc(36), ph = sc(30);
        glass(x0 - pad, y, pw, ph, ph * 0.5f, 0.70f);
        fillCircle(x0 + sc(6), y + ph * 0.5f, sc(3.5f), showAllTeams ? kCyan : kAmber);
        text(place, x0 + sc(16), y, pw - sc(16), ph, tfBody_, kWhite);
    }
}

void Renderer::drawWatchAiTelemetry(const GameState& s, const FrameParams& fp, const Player* spec) {
    const GameMap& map = getGameMap();
    const float rSize = sc(280), rPad = sc(8);
    const float rAsp = map.depth / std::max(1.0f, map.width);
    const float boxH = std::clamp(rSize * rAsp, sc(110), rSize);
    const float x = sc(8);
    const float y = sc(16) + boxH + rPad + sc(48);
    const float w = rSize + rPad * 2;
    const float rowH = sc(22);
    const int nRows = std::min<int>(static_cast<int>(s.players.size()), 12);
    const float maxH = std::max(sc(120), float(height_) - y - sc(148));
    const float wantH = sc(34) + static_cast<float>(nRows) * rowH + sc(10);
    const float ph = std::min(wantH, maxH);
    if (ph < sc(90)) return;

    int stuckCount = 0;
    for (const Player& p : s.players) if (p.alive && p.bot.stuckTimer > 1.2f) ++stuckCount;

    glass(x, y, w, ph, sc(10), 0.76f);
    fillRound(x, y + sc(8), sc(3), sc(18), sc(1.5f), kCyan);
    static const char* kSkillLbl[4] = {"RECRUIT", "VETERAN", "ELITE", "SPEC OPS"};
    char hdr[64];
    std::snprintf(hdr, sizeof(hdr), "AI MONITOR  \xC2\xB7  %s", kSkillLbl[std::clamp(s.botSkill, 0, 3)]);
    text(hdr, x + sc(10), y + sc(6), w - sc(86), sc(20), tfTiny_, kCyan);

    // Stuck bot warning badge (green 0 when clear, pulsing red if any bot is snagged!)
    char stBuf[24];
    std::snprintf(stBuf, sizeof(stBuf), "STUCK: %d", stuckCount);
    const float stW = sc(68);
    const float pulse = stuckCount > 0 ? (0.65f + 0.35f * std::sin(frameTime_ * 9.0f)) : 1.0f;
    fillRound(x + w - stW - sc(8), y + sc(6), stW, sc(18), sc(4),
              stuckCount > 0 ? rgba(0.92f, 0.20f, 0.16f, 0.30f * pulse) : rgba(0.24f, 0.90f, 0.50f, 0.14f));
    text(stBuf, x + w - stW - sc(8), y + sc(6), stW, sc(18), tfTiny_,
         stuckCount > 0 ? rgba(1.0f, 0.42f, 0.36f, pulse) : rgba(0.42f, 0.96f, 0.62f), DWRITE_TEXT_ALIGNMENT_CENTER);
    fillRect(x + sc(8), y + sc(28), w - sc(16), sc(1), rgba(1, 1, 1, 0.10f));

    float ry = y + sc(33);
    for (size_t i = 0; i < s.players.size() && ry + rowH <= y + ph - sc(4); ++i) {
        const Player& p = s.players[i];
        const bool watched = spec && p.id == spec->id && fp.spectateCam != SpectateCamMode::FreeCam;
        const D2D1_COLOR_F tc = teamColor(p.team);
        const AiIntentTag intent = classifyBotIntent(s, p);
        if (watched) {
            fillRound(x + sc(5), ry, w - sc(10), rowH - sc(2), sc(4), rgba(tc.r, tc.g, tc.b, 0.22f));
            strokeRound(x + sc(5), ry, w - sc(10), rowH - sc(2), sc(4), rgba(tc.r, tc.g, tc.b, 0.65f));
        } else if (p.alive && p.bot.stuckTimer > 1.2f) {
            fillRound(x + sc(5), ry, w - sc(10), rowH - sc(2), sc(4), rgba(0.92f, 0.18f, 0.15f, 0.22f));
        }
        // Key shortcut index [1..9, 0] + Name
        char nBuf[40];
        if (i < 10) std::snprintf(nBuf, sizeof(nBuf), "%d  %s", static_cast<int>((i + 1) % 10), p.name.c_str());
        else std::snprintf(nBuf, sizeof(nBuf), "   %s", p.name.c_str());
        text(nBuf, x + sc(10), ry, sc(106), rowH - sc(2), tfTiny_, p.alive ? (watched ? kWhite : tc) : kFaintHud);

        // Mini HP bar / number
        if (p.alive) {
            const float hpF = clampf(p.health / 100.0f, 0.0f, 1.0f);
            fillRound(x + sc(114), ry + sc(8), sc(36), sc(4), sc(2), rgba(1, 1, 1, 0.12f));
            fillRound(x + sc(114), ry + sc(8), sc(36) * hpF, sc(4), sc(2), hpF > 0.35f ? rgba(0.32f, 0.94f, 0.54f) : kRed);
        }
        // AI state tag
        text(intent.shortLbl, x + sc(155), ry, sc(74), rowH - sc(2), tfTiny_, intent.col, DWRITE_TEXT_ALIGNMENT_CENTER);
        // K-D
        char kdBuf[16];
        std::snprintf(kdBuf, sizeof(kdBuf), "%d-%d", p.kills, p.deaths);
        text(kdBuf, x + w - sc(56), ry, sc(46), rowH - sc(2), tfTiny_, p.alive ? kDim : kFaintHud, DWRITE_TEXT_ALIGNMENT_TRAILING);
        ry += rowH;
    }
}

void Renderer::drawVitals(const Player& p) {
    const float H = float(height_);
    const float pw = sc(360), ph = sc(70);
    const float x = sc(16), y = H - ph - sc(16);
    glass(x, y, pw, ph, sc(12), 0.74f);
    const float half = pw * 0.5f;

    // Health: a cross, the number, and a bar (emerald adrenaline pulse when Med-Stim active, amber when hurt, red when low).
    const float hp = clampf(p.health / 100.0f, 0.0f, 1.0f);
    const D2D1_COLOR_F hc = p.adrenalineTimer > 0.0f ? kGreen
                          : p.health <= 20.0f        ? kRed
                          : p.health <= 50.0f        ? kAmber
                                                     : kWhite;
    if (p.adrenalineTimer > 0.0f) {
        const float ap = 0.55f + 0.45f * std::sin(frameTime_ * 9.0f);
        strokeRound(x + 0.5f, y + 0.5f, pw - 1, ph - 1, sc(12), rgba(0.30f, 0.96f, 0.48f, ap), sc(1.8f));
        const float ax = x + pw + sc(10), ay = y + ph * 0.5f - sc(12);
        fillRound(ax, ay, sc(96), sc(24), sc(6), rgba(0.05f, 0.22f, 0.10f, 0.85f));
        strokeRound(ax + 0.5f, ay + 0.5f, sc(95), sc(23), sc(6), rgba(0.32f, 0.96f, 0.50f, ap));
        text("ADRENALINE", ax, ay, sc(96), sc(24), tfTiny_, kGreen, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    float cx = x + sc(26), cy = y + sc(28);
    fillRound(cx - sc(4), cy - sc(11), sc(8), sc(22), sc(2), hc);
    fillRound(cx - sc(11), cy - sc(4), sc(22), sc(8), sc(2), hc);
    text(std::to_string(static_cast<int>(std::ceil(p.health))), x + sc(46), y + sc(2), sc(110), sc(50), tfLarge_, hc);
    const float bx = x + sc(16), bw = half - sc(28), by = y + ph - sc(16);
    fillRound(bx, by, bw, sc(6), sc(3), rgba(1, 1, 1, 0.12f));
    if (hp > 0.0f) fillRound(bx, by, std::max(sc(6), bw * hp), sc(6), sc(3), hc);

    // Armour: a shield, the number, a cyan bar.
    const float ax = x + half + sc(8);
    const D2D1_COLOR_F ac = p.armor > 0.0f ? kCyan : rgba(0.5f, 0.5f, 0.5f);
    ID2D1PathGeometry* geo = nullptr;
    if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&geo))) {
        ID2D1GeometrySink* sink = nullptr;
        geo->Open(&sink);
        const float sy = y + sc(8);
        sink->BeginFigure(D2D1::Point2F(ax, sy + sc(6)), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(ax + sc(11), sy + sc(2)));
        sink->AddLine(D2D1::Point2F(ax + sc(22), sy + sc(6)));
        sink->AddLine(D2D1::Point2F(ax + sc(20), sy + sc(26)));
        sink->AddLine(D2D1::Point2F(ax + sc(11), sy + sc(36)));
        sink->AddLine(D2D1::Point2F(ax + sc(2), sy + sc(26)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();
        brush_->SetColor(ac);
        d2dRt_->FillGeometry(geo, brush_);
        geo->Release();
    }
    if (p.helmet) text("H", ax, y + sc(10), sc(22), sc(30), tfSmall_, rgba(0, 0, 0), DWRITE_TEXT_ALIGNMENT_CENTER);
    text(std::to_string(static_cast<int>(std::ceil(p.armor))), ax + sc(30), y + sc(2), sc(100), sc(50), tfLarge_,
         p.armor > 0.0f ? kWhite : rgba(0.5f, 0.5f, 0.5f));
    const float ap = clampf(p.armor / 100.0f, 0.0f, 1.0f);
    const float abx = x + half + sc(8), abw = half - sc(24);
    fillRound(abx, by, abw, sc(6), sc(3), rgba(1, 1, 1, 0.12f));
    if (ap > 0.0f) fillRound(abx, by, std::max(sc(6), abw * ap), sc(6), sc(3), ac);
    fillRect(x + half - sc(2), y + sc(14), sc(1), ph - sc(28), kEdge);

    // Compact tactical stance / movement badge above Vitals.
    const char* stance = !p.grounded ? "AIRBORNE" : p.isProne ? "PRONE" : p.crouch ? "CROUCH" : p.sprinting ? "SPRINT" : (p.scopeLevel > 0 ? "ADS" : nullptr);
    if (stance) {
        D2D1_COLOR_F scCol = p.sprinting ? kAmber : p.isProne ? kGreen : p.crouch ? kCyan : kWhite;
        pill(x + sc(48), y - sc(16), stance, tfSmall_, scCol, 0.22f);
    }
    if (p.defuseKit) pill(x + pw - sc(30), y + sc(26), "KIT", tfSmall_, kGreen, 0.25f);
}

void Renderer::drawAmmo(const Player& p) {
    const float W = float(width_), H = float(height_);
    WeaponId w = p.activeWeapon();
    const WeaponSpec& spec = getWeaponSpec(w);
    const float pw = sc(300), ph = sc(70);
    const float x = W - pw - sc(16), y = H - ph - sc(16);
    glass(x, y, pw, ph, sc(12), 0.74f);
    if (spec.magSize > 0) {
        const int cap = std::max(1, p.effectiveMagSize(w));
        int mag = p.activeSlot == WeaponSlot::Primary ? p.primaryMag : p.secondaryMag;
        int res = p.activeSlot == WeaponSlot::Primary ? p.primaryReserve : p.secondaryReserve;
        const bool low = mag <= cap / 5;
        const D2D1_COLOR_F mc = low ? kRed : kWhite;
        text(spec.name, x + sc(18), y + sc(8), pw - sc(150), sc(22), tfSmall_, kDim);
        text(std::to_string(mag), x + pw - sc(170), y - sc(4), sc(100), sc(60), tfHuge_, mc, DWRITE_TEXT_ALIGNMENT_TRAILING);
        text("/ " + std::to_string(res), x + pw - sc(66), y + sc(10), sc(60), sc(40), tfMed_, kDim);
        // The magazine as pips (one per round; a bar for big magazines).
        const float bx = x + sc(18), by = y + ph - sc(18), bw = pw - sc(190);
        const float frac = clampf(float(mag) / float(cap), 0.0f, 1.0f);
        if (cap <= 12) {
            const float gap = sc(2), pipW = (bw - gap * (cap - 1)) / cap;
            for (int i = 0; i < cap; ++i)
                fillRect(bx + i * (pipW + gap), by, pipW, sc(8), i < mag ? (low ? kRed : kAmber) : rgba(1, 1, 1, 0.12f));
        } else {
            fillRound(bx, by, bw, sc(6), sc(3), rgba(1, 1, 1, 0.12f));
            if (frac > 0.0f) fillRound(bx, by, std::max(sc(6), bw * frac), sc(6), sc(3), low ? kRed : kAmber);
        }
        if (p.reloadLeft > 0.0f) {
            const float rw = textWidth("RELOADING", tfBody_) + sc(24);
            fillRound(x + pw - rw, y - sc(38), rw, sc(30), sc(15), rgba(0.98f, 0.64f, 0.16f, 0.22f));
            strokeRound(x + pw - rw + 0.5f, y - sc(38) + 0.5f, rw - 1, sc(29), sc(15), kAmber);
            text("RELOADING", x + pw - rw, y - sc(38), rw, sc(30), tfBody_, kAmber, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    } else {
        text(spec.name, x, y, pw - sc(18), ph, tfMed_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    if (pickupToastT_ > 0.01f && !pickupToastText_.empty()) {
        const float a = clampf(pickupToastT_ / 0.4f, 0.0f, 1.0f);
        const float pw2 = textWidth(pickupToastText_, tfSmall_) + sc(24);
        const float px2 = x + pw - pw2;
        const float py2 = y - (p.reloadLeft > 0.0f ? sc(72) : sc(36));
        fillRound(px2, py2, pw2, sc(26), sc(13), rgba(0.18f, 0.85f, 0.42f, 0.22f * a));
        strokeRound(px2 + 0.5f, py2 + 0.5f, pw2 - 1, sc(25), sc(13), rgba(0.28f, 0.92f, 0.48f, 0.85f * a));
        text(pickupToastText_, px2, py2, pw2, sc(26), tfSmall_, rgba(0.75f, 1.0f, 0.82f, a), DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // The inventory above: a key cap with the slot, the name; the one in hand on a glass row with an amber edge.
    struct Row {
        int slot;
        std::string label;
        bool active;
    };
    std::vector<Row> rows;
    auto add = [&](int slot, WeaponId id, bool active) { rows.push_back({slot, getWeaponSpec(id).name, active}); };
    auto guns = [&](int slot, const std::vector<WeaponId>& owned, WeaponId held, WeaponSlot ws) { // every gun carried
        if (owned.empty() && held != WeaponId::None) add(slot, held, p.activeSlot == ws);
        for (WeaponId w : owned) add(slot, w, p.activeSlot == ws && held == w);
    };
    guns(1, p.ownedPrimaries, p.primary, WeaponSlot::Primary);
    guns(2, p.ownedSecondaries, p.secondary, WeaponSlot::Secondary);
    if (p.hasKnife) add(3, WeaponId::Knife, p.activeSlot == WeaponSlot::Knife);
    for (size_t i = 0; i < p.grenades.size(); ++i)
        add(4, p.grenades[i], p.activeSlot == WeaponSlot::Grenade && static_cast<int>(i) == p.activeGrenadeIdx);
    if (p.hasC4) add(5, WeaponId::C4, p.activeSlot == WeaponSlot::Bomb);
    const float rowH = sc(32), gap = sc(4);
    float ry = y - sc(48) - rows.size() * (rowH + gap);
    const float right = x + pw;
    for (const Row& r : rows) {
        const float nw = textWidth(r.label, tfBody_);
        const float rw = nw + sc(26) + sc(36);
        const float rx0 = right - rw;
        glass(rx0, ry, rw, rowH, sc(8), r.active ? 0.80f : 0.50f);
        if (r.active) fillRound(rx0 + rw - sc(5), ry + sc(7), sc(3), rowH - sc(14), sc(1.5f), kAmber);
        const D2D1_COLOR_F ink = r.active ? kWhite : rgba(0.80f, 0.82f, 0.85f, 0.85f);
        static const BindAction kSlotBinds[5] = {BindAction::Slot1, BindAction::Slot2, BindAction::Slot3, BindAction::Slot4, BindAction::Slot5};
        const std::string slotCap = (activeBinds_ && r.slot >= 1 && r.slot <= 5) ? keyName(activeBinds_->key(kSlotBinds[r.slot - 1]))
                                                                                 : std::to_string(r.slot);
        const float capW = keyCap(rx0 + sc(8), ry + rowH * 0.5f, slotCap, tfSmall_);
        textS(r.label, rx0 + sc(16) + capW, ry, nw + sc(8), rowH, tfBody_, ink);
        ry += rowH + gap;
    }

    // Active tactical gear pills (Claymore, Med-Stim, Suppressor, Flares, Flashlight, Laser, NVG) neatly above ammo pill.
    {
        const std::string kFlash = activeBinds_ ? keyName(activeBinds_->key(BindAction::Flashlight)) : "T";
        const std::string kLaser = activeBinds_ ? keyName(activeBinds_->key(BindAction::Laser)) : "L";
        const std::string kNvg = activeBinds_ ? keyName(activeBinds_->key(BindAction::NightVision)) : "N";
        struct Tag { std::string txt; D2D1_COLOR_F col; bool on; };
        const Tag tags[7] = {
            {"CLAYMORE x" + std::to_string(p.claymores) + (gamepadActive_ ? " [LB]" : " [J]"), {1.0f, 0.48f, 0.24f, 1.0f}, p.claymores > 0},
            {"STIM x" + std::to_string(p.medStims) + (gamepadActive_ ? " [RB]" : " [M]"),      {0.34f, 0.98f, 0.54f, 1.0f}, p.medStims > 0},
            {gamepadActive_ ? "SUPP [K]" : "SUPP [K]", {0.72f, 0.84f, 0.98f, 1.0f}, p.isSuppressed()},
            {"FLARE x" + std::to_string(p.flares) + " [H]", {1.0f, 0.36f, 0.30f, 1.0f}, p.flares > 0},
            {"FLASH [" + kFlash + "]", kAmber, flashlightOn_},
            {"LASER [" + kLaser + "]", kGreen, laserOn_},
            {"NVG [" + kNvg + "]",     kCyan,  nvgOn_},
        };
        float tx = x + pw;
        const float ty = y - sc(26);
        const float th = sc(20);
        for (int i = 6; i >= 0; --i) {
            if (!tags[i].on) continue;
            float tw = textWidth(tags[i].txt, tfSmall_) + sc(14);
            tx -= tw;
            glass(tx, ty, tw, th, sc(6), 0.78f);
            text(tags[i].txt, tx, ty, tw, th, tfSmall_, tags[i].col, DWRITE_TEXT_ALIGNMENT_CENTER);
            tx -= sc(5);
        }
    }
}

void Renderer::drawScorestreaks(const GameState& s, const Player& p) {
    const float W = float(width_), H = float(height_);
    const float dockW = sc(196), rowH = sc(30), gap = sc(4);
    const float x = W - dockW - sc(16);
    // Positioned cleanly mid-right, well clear of the weapon list below and killfeed above
    const float topY = H * 0.44f;
    const float uavRem = s.uavTimer[p.team == Team::T ? 0 : 1];

    struct StreakRow {
        const char* key;
        const char* name;
        int need;
        bool ready;
        bool active;
        float activeSec;
    };
    const StreakRow rows[3] = {
        {gamepadActive_ ? "D-UP" : "6", "RECON UAV",   3, p.uavReady,       uavRem > 0.0f, uavRem},
        {gamepadActive_ ? "D-RT" : "7", "SUPPLY DROP", 5, p.supplyReady,    false,         0.0f},
        {gamepadActive_ ? "D-DN" : "8", "ARTILLERY",   7, p.artilleryReady, false,         0.0f},
    };

    // Compact streak header pill
    char hdr[40];
    std::snprintf(hdr, sizeof(hdr), "STREAK  %d", p.killStreak);
    text(hdr, x, topY - sc(20), dockW, sc(18), tfTiny_, p.killStreak > 0 ? kAccent : kFaintHud, DWRITE_TEXT_ALIGNMENT_TRAILING);

    for (int i = 0; i < 3; ++i) {
        const auto& r = rows[i];
        const float y = topY + i * (rowH + gap);
        const float prog = r.ready ? 1.0f : clampf(float(p.killStreak) / float(r.need), 0.0f, 1.0f);
        glass(x, y, dockW, rowH, sc(7), r.ready ? 0.86f : 0.52f);
        if (r.active) {
            strokeRound(x + 0.5f, y + 0.5f, dockW - 1, rowH - 1, sc(7), rgba(0.28f, 0.96f, 0.58f, 0.90f), sc(1.4f));
        } else if (r.ready) {
            const float pulse = 0.65f + 0.35f * std::sin(frameTime_ * 6.5f);
            strokeRound(x + 0.5f, y + 0.5f, dockW - 1, rowH - 1, sc(7), rgba(0.98f, 0.68f, 0.16f, pulse), sc(1.5f));
        }
        // Subtle progress fill along bottom edge
        fillRect(x + sc(6), y + rowH - sc(3.5f), (dockW - sc(12)) * prog, sc(2.5f),
                 r.active ? kGreen : (r.ready ? kAccent : rgba(0.55f, 0.62f, 0.72f, 0.45f)));

        const float capW = keyCap(x + sc(8), y + rowH * 0.5f, r.key, tfTiny_);
        textS(r.name, x + sc(14) + capW, y, sc(112), rowH - sc(2), tfTiny_, r.ready || r.active ? kWhite : kDim);

        char st[20];
        D2D1_COLOR_F stCol = kFaintHud;
        if (r.active) {
            std::snprintf(st, sizeof(st), "%.0fs", std::ceil(r.activeSec));
            stCol = kGreen;
        } else if (r.ready) {
            std::snprintf(st, sizeof(st), "READY");
            stCol = kAccent;
        } else {
            std::snprintf(st, sizeof(st), "%d/%d", std::min(p.killStreak, r.need), r.need);
        }
        text(st, x + dockW - sc(54), y, sc(46), rowH - sc(2), tfTiny_, stCol, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
}

void Renderer::drawPrompts(const GameState& s, const Player& p) {
    float W = float(width_), H = float(height_);
    const GameMap& map = getGameMap();
    std::string prompt;
    float progress = -1.0f;
    std::string progressLabel;

    const std::string useKey = gamepadActive_ ? "X" : (activeBinds_ ? keyName(activeBinds_->key(BindAction::Use)) : "E");
    const std::string fireKey = gamepadActive_ ? "RT" : (activeBinds_ ? keyName(activeBinds_->key(BindAction::Fire)) : "LMB");
    const std::string buyKey = gamepadActive_ ? "BACK" : (activeBinds_ ? keyName(activeBinds_->key(BindAction::Loadout)) : "B");

    if (s.phase == Phase::Live) {
        char lbl;
        if (p.hasC4 && isPlayerInBombSite(map, p, lbl))
            prompt = "Hold " + useKey + " (or " + fireKey + " with C4 out) to plant the bomb";
        if (p.team == Team::CT && s.bomb.state == BombState::Planted && length(p.pos - s.bomb.pos) <= MatchConfig::kUseRadius) {
            prompt = p.defuseKit ? ("Hold " + useKey + " to defuse (kit: 5s)") : ("Hold " + useKey + " to defuse (10s - no kit)");
        }
        if (s.bomb.state == BombState::Carried && s.bomb.carrierId == p.id && s.bomb.plantProgress > 0.0f) {
            progress = s.bomb.plantProgress / MatchConfig::kPlantTime;
            progressLabel = "PLANTING";
        }
        if (s.bomb.state == BombState::Planted && s.bomb.defuserId == p.id && s.bomb.defuseProgress > 0.0f) {
            progress = s.bomb.defuseProgress / (p.defuseKit ? MatchConfig::kDefuseKitTime : MatchConfig::kDefuseTime);
            progressLabel = "DEFUSING";
        }
        if (s.mode == GameMode::Versus && s.versus.objective == Objective::Flag) {
            const TeamFlag& enemyFlag = s.versus.flags[1 - sideIndex(p.team)];
            if (enemyFlag.carrier == p.id && enemyFlag.captureProgress > 0.0f) {
                progress = enemyFlag.captureProgress / VersusConfig::kCaptureHoldTime;
                const float rem = std::max(0.0f, VersusConfig::kCaptureHoldTime - enemyFlag.captureProgress);
                char cbuf[64];
                std::snprintf(cbuf, sizeof(cbuf), "CAPTURING FLAG  \xC2\xB7  %.1fs", rem);
                progressLabel = cbuf;
                prompt = "Stay inside your base circle to capture the flag";
            }
        }
    }
    if (prompt.empty() && p.human) {
        for (const auto& d : s.drops) {
            if (d.isDefuseKit || d.pickupCooldown > 0.0f) continue;
            if (length(d.pos - p.pos) < 1.9f) {
                prompt = "Press " + useKey + " to pick up " + getWeaponSpec(d.weapon).name;
                break;
            }
        }
    }
    if (prompt.empty() && p.human && canPlayerBuy(s, p)) {
        float left = s.phase == Phase::Freeze ? s.phaseTime + MatchConfig::kBuyTime : MatchConfig::kBuyTime - s.roundElapsed;
        char buf[96];
        if (s.freeArsenal) {
            if (s.phase == Phase::Freeze) prompt = "Press " + buyKey + " to choose your weapon";
        } else {
            std::snprintf(buf, sizeof(buf), "Press %s to buy  \xC2\xB7  %d s", buyKey.c_str(), static_cast<int>(std::ceil(left)));
            prompt = buf;
        }
    }
    if (!prompt.empty()) {
        // "Press E to ..." / "Hold E ...": the key goes in a key cap.
        std::string verb, key, rest = prompt;
        for (const char* v : {"Press ", "Hold "}) {
            if (prompt.rfind(v, 0) == 0) {
                const size_t a = std::strlen(v), b = prompt.find(' ', a);
                if (b != std::string::npos) {
                    verb = prompt.substr(0, a - 1);
                    key = prompt.substr(a, b - a);
                    rest = prompt.substr(b + 1);
                }
            }
        }
        const float vw = verb.empty() ? 0.0f : textWidth(verb, tfBody_) + sc(8);
        const float kw = key.empty() ? 0.0f : std::max(sc(26), textWidth(key, tfSmall_) + sc(14)) + sc(8);
        const float tw = textWidth(rest, tfBody_);
        const float total = vw + kw + tw + sc(36), ph = sc(42);
        const float px = W * 0.5f - total * 0.5f, py = H * 0.70f;
        glass(px, py, total, ph, ph * 0.5f, 0.72f);
        float cx = px + sc(18);
        if (!verb.empty()) {
            text(verb, cx, py, vw, ph, tfBody_, kDim);
            cx += vw;
        }
        if (!key.empty()) cx += keyCap(cx, py + ph * 0.5f, key, tfSmall_) + sc(8);
        text(rest, cx, py, tw + sc(4), ph, tfBody_, kWhite);
    }

    if (progress >= 0.0f) {
        float bw = sc(360), bh = sc(10);
        float bx = W * 0.5f - bw * 0.5f, by = H * 0.62f;
        textS(progressLabel, bx, by - sc(30), bw, sc(28), tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        fillRound(bx, by, bw, bh, bh * 0.5f, rgba(0, 0, 0, 0.6f));
        fillRound(bx, by, std::max(bh, bw * clampf(progress, 0.0f, 1.0f)), bh, bh * 0.5f, kAmber);
    }
}

// The free arsenal's weapon menu (B): pick any gun in play, no prices. Armour, helmet, grenades and the CT kit come
// with every round, so there is nothing else to get.
void Renderer::drawBuyMenu(const GameState& s, const Player& p, POINT mouse) {
    float W = float(width_), H = float(height_);
    float pw = sc(1180), ph = sc(640);
    float px = W * 0.5f - pw * 0.5f, py = H * 0.5f - ph * 0.5f;
    fillRect(px, py, pw, ph, kPanelSolid);
    strokeRect(px, py, pw, ph, rgba(1, 1, 1, 0.12f));
    text("BUY MENU", px + sc(24), py + sc(12), sc(400), sc(50), tfLarge_, kWhite);
    textS(money(p.money), px + pw - sc(324), py + sc(12), sc(300), sc(50), tfLarge_, kGreen, DWRITE_TEXT_ALIGNMENT_TRAILING);
    float left = s.phase == Phase::Freeze ? s.phaseTime + MatchConfig::kBuyTime : MatchConfig::kBuyTime - s.roundElapsed;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Buy time remaining: %d s", static_cast<int>(std::ceil(std::max(0.0f, left))));
    text(buf, px + sc(24), py + sc(58), sc(400), sc(26), tfBody_, kDim);

    struct Col {
        const char* title;
        std::vector<WeaponId> items;
    };
    // The guns in play (kArsenalGuns) by kind, then the grenades.
    std::vector<Col> cols = {
        {"PISTOLS", {}},
        {"RIFLES", {}},
        {"SNIPERS", {}},
        {"GRENADES", {WeaponId::HeGrenade, WeaponId::Flashbang, WeaponId::SmokeGrenade}},
    };
    for (WeaponId id : kArsenalGuns) {
        WeaponCategory cat = getWeaponSpec(id).category;
        cols[cat == WeaponCategory::Pistol ? 0 : cat == WeaponCategory::Sniper ? 2 : 1].items.push_back(id);
    }
    float colW = sc(270), colGap = sc(18);
    float cx = px + sc(24);
    float top = py + sc(100);
    float itemH = sc(62);
    for (const Col& c : cols) {
        text(c.title, cx, top, colW, sc(30), tfMed_, kAccent);
        float y = top + sc(38);
        for (WeaponId id : c.items) {
            if (!weaponAllowedForTeam(id, p.team)) continue;
            const WeaponSpec& spec = getWeaponSpec(id);
            bool owned = ownsWeapon(p, id);
            bool afford = p.money >= spec.price;
            bool hover = mouse.x >= cx && mouse.x <= cx + colW && mouse.y >= y && mouse.y <= y + itemH - sc(8);
            D2D1_COLOR_F bg = owned ? rgba(0.15f, 0.32f, 0.17f, 0.95f) : rgba(0.15f, 0.17f, 0.20f, 0.95f);
            if (hover) bg = owned ? rgba(0.2f, 0.42f, 0.22f, 1) : rgba(0.26f, 0.29f, 0.33f, 1);
            fillRect(cx, y, colW, itemH - sc(8), bg);
            strokeRect(cx, y, colW, itemH - sc(8), hover ? rgba(1, 1, 1, 0.5f) : rgba(1, 1, 1, 0.1f));
            D2D1_COLOR_F nameCol = afford || owned ? kWhite : rgba(0.5f, 0.5f, 0.5f);
            text(spec.name, cx + sc(12), y, colW - sc(100), itemH - sc(8), tfBody_, nameCol);
            text(money(spec.price), cx + colW - sc(100), y, sc(88), itemH - sc(8), tfBody_, afford ? kGreen : kRed,
                 DWRITE_TEXT_ALIGNMENT_TRAILING);
            clickTargets_.push_back({cx, y, colW, itemH - sc(8), {UiAction::BuyWeapon, static_cast<int>(id)}});
            y += itemH;
        }
        cx += colW + colGap;
    }

    // Gear row
    float gy = py + ph - sc(150);
    text("GEAR", px + sc(24), gy, sc(300), sc(30), tfMed_, kAccent);
    gy += sc(38);
    struct Gear {
        const char* name;
        int price;
        int id;
        bool owned;
    };
    int helmetPrice = p.armor >= 100.0f ? MatchConfig::kHelmetUpgradePrice : MatchConfig::kHelmetFullPrice;
    std::vector<Gear> gear = {
        {"Kevlar Vest", MatchConfig::kKevlarPrice, 1, p.armor >= 100.0f},
        {"Kevlar + Helmet", helmetPrice, 2, p.armor >= 100.0f && p.helmet},
    };
    if (p.team == Team::CT) gear.push_back({"Defuse Kit", MatchConfig::kDefuseKitPrice, 3, p.defuseKit});
    float gx = px + sc(24);
    for (const Gear& g : gear) {
        bool afford = p.money >= g.price;
        bool hover = mouse.x >= gx && mouse.x <= gx + colW && mouse.y >= gy && mouse.y <= gy + itemH - sc(8);
        D2D1_COLOR_F bg = g.owned ? rgba(0.15f, 0.32f, 0.17f, 0.95f) : rgba(0.15f, 0.17f, 0.20f, 0.95f);
        if (hover && !g.owned) bg = rgba(0.26f, 0.29f, 0.33f, 1);
        fillRect(gx, gy, colW, itemH - sc(8), bg);
        strokeRect(gx, gy, colW, itemH - sc(8), hover ? rgba(1, 1, 1, 0.5f) : rgba(1, 1, 1, 0.1f));
        text(g.name, gx + sc(12), gy, colW - sc(100), itemH - sc(8), tfBody_, afford || g.owned ? kWhite : rgba(0.5f, 0.5f, 0.5f));
        text(money(g.price), gx + colW - sc(100), gy, sc(88), itemH - sc(8), tfBody_, afford ? kGreen : kRed,
             DWRITE_TEXT_ALIGNMENT_TRAILING);
        if (!g.owned) clickTargets_.push_back({gx, gy, colW, itemH - sc(8), {UiAction::BuyGear, g.id}});
        gx += colW + colGap;
    }
    text("Left click: buy   ·   Right click: sell back (this round)   ·   B / Esc: close", px, py + ph - sc(40), pw, sc(30),
         tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
    button(px + pw - sc(150), py + ph - sc(96), sc(126), sc(44), "CLOSE", {UiAction::CloseBuy, 0}, mouse);
}

void Renderer::drawScoreboard(const GameState& s, int localId, bool toggleMode) {
    float W = float(width_), H = float(height_);
    const bool versus = s.mode == GameMode::Versus;
    const bool history = !versus || s.versus.objective == Objective::Bomb; // the strip of past rounds
    int count[2] = {0, 0};
    for (const Player& p : s.players) ++count[sideIndex(p.team)];
    // Full teams get tighter rows, so 24 players fit on the screen.
    const float rowH = count[0] + count[1] > 16 ? sc(23) : (count[0] + count[1] > 10 ? sc(28) : sc(34));
    const float pw = sc(980);
    const float ph = sc(142) + rowH * (count[0] + count[1]) + rowH * 2 + sc(40) + (history ? sc(40) : 0.0f);
    const float px = W * 0.5f - pw * 0.5f, py = std::max(sc(70), H * 0.5f - ph * 0.5f - sc(20));
    glass(px, py, pw, ph, sc(14), 0.90f);
    const Player* local = findPlayer(s, localId);
    Team myTeam = local ? local->team : Team::T;

    fillRect(px + sc(28), py + sc(22), sc(40), sc(4), kAmber);
    fillRect(px + sc(72), py + sc(22), sc(12), sc(4), kCyan);
    text("LEADERBOARD", px + sc(94), py + sc(14), sc(200), sc(20), tfSmall_, kAmber);
    char buf[128];
    if (versus && s.versus.objective == Objective::Flag) std::snprintf(buf, sizeof(buf), "Capture the Flag");
    else if (versus && s.versus.objective == Objective::Domination) std::snprintf(buf, sizeof(buf), "Domination  \xC2\xB7  First to %d", VersusConfig::kDomPointsToWin);
    else if (versus && s.versus.objective == Objective::GunGame) std::snprintf(buf, sizeof(buf), "Gun Game  \xC2\xB7  %d Weapon Escalation", VersusConfig::kGunGameTiers);
    else if (versus && s.versus.objective == Objective::Points) std::snprintf(buf, sizeof(buf), "Team Points  \xC2\xB7  First to %d", VersusConfig::kPointsToWin);
    else if (versus) std::snprintf(buf, sizeof(buf), "Bomb  \xC2\xB7  Round %d", s.round);
    else std::snprintf(buf, sizeof(buf), "Competitive  \xC2\xB7  Round %d", s.round);
    text(buf, px + sc(28), py + sc(34), pw, sc(40), tfLarge_, kWhite);
    text(getGameMap().name, px, py + sc(42), pw - sc(28), sc(30), tfBody_, kDim, DWRITE_TEXT_ALIGNMENT_TRAILING);

    float colName = px + sc(60), colMoney = px + sc(470), colK = px + sc(600), colA = px + sc(680), colD = px + sc(760),
          colS = px + sc(850);
    float y = py + sc(88);
    if (!s.freeArsenal) text("MONEY", colMoney, y, sc(100), rowH, tfSmall_, kFaintHud);
    if (versus) text("RESPAWNS", colMoney, y, sc(110), rowH, tfSmall_, kFaintHud);
    text("K", colK, y, sc(60), rowH, tfSmall_, kFaintHud);
    text("A", colA, y, sc(60), rowH, tfSmall_, kFaintHud);
    text("D", colD, y, sc(60), rowH, tfSmall_, kFaintHud);
    text("SCORE", colS, y, sc(100), rowH, tfSmall_, kFaintHud);
    y += rowH;

    const Team firstTeam = versus ? (isTeamA(Team::T) ? Team::T : Team::CT) : Team::CT; // (Team A on top)
    const Team order[2] = {firstTeam, firstTeam == Team::T ? Team::CT : Team::T};
    for (Team team : order) {
        D2D1_COLOR_F tc = teamColor(team);
        fillRound(px + sc(16), y, pw - sc(32), rowH, sc(8), rgba(tc.r, tc.g, tc.b, 0.16f));
        fillRound(px + sc(16), y + sc(6), sc(4), rowH - sc(12), sc(2), tc);
        int score = team == Team::CT ? s.scoreCT : s.scoreT;
        text(std::to_string(score), px + sc(18), y, sc(40), rowH, tfMed_, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
        text(teamName(team), colName, y, sc(400), rowH, tfMed_, tc);
        y += rowH + sc(4);
        std::vector<const Player*> rows;
        for (const Player& p : s.players) {
            if (p.team == team) rows.push_back(&p);
        }
        std::sort(rows.begin(), rows.end(), [](const Player* a, const Player* b) { return a->score > b->score; });
        for (const Player* p : rows) {
            bool me = p->id == localId;
            if (me) {
                fillRound(px + sc(16), y, pw - sc(32), rowH - sc(2), sc(6), rgba(0.98f, 0.64f, 0.16f, 0.12f));
                strokeRound(px + sc(16) + 0.5f, y + 0.5f, pw - sc(33), rowH - sc(3), sc(6), rgba(0.98f, 0.64f, 0.16f, 0.5f));
            }
            D2D1_COLOR_F c = p->alive ? kWhite : rgba(0.5f, 0.5f, 0.5f);
            text(p->name, colName, y, sc(400), rowH, tfBody_, c);
            if (!p->alive) {
                const bool back = versus && p->respawnTimer >= 0.0f;
                pill(colName + sc(330), y + rowH * 0.5f, back ? "RESPAWNING" : (p->outOfLives ? "OUT" : "DOWN"), tfSmall_,
                     back ? kAmber : kRed, 0.18f);
            }
            if (versus) text(std::to_string(p->respawnsLeft), colMoney, y, sc(100), rowH, tfBody_, c);
            if (p->team == myTeam && !s.freeArsenal) text(money(p->money), colMoney, y, sc(120), rowH, tfBody_, kGreen);
            text(std::to_string(p->kills), colK, y, sc(60), rowH, tfBody_, c);
            text(std::to_string(p->assists), colA, y, sc(60), rowH, tfBody_, c);
            text(std::to_string(p->deaths), colD, y, sc(60), rowH, tfBody_, c);
            text(std::to_string(p->score), colS, y, sc(80), rowH, tfBody_, c);
            y += rowH;
        }
        y += sc(10);
    }

    // Round history strip (rounds only) + close hint
    if (history) {
        float hx = px + sc(20), hy = y + sc(6);
        float cell = sc(30);
        for (const RoundRecord& r : s.roundHistory) {
            D2D1_COLOR_F tc = teamColor(r.winner);
            fillRound(hx, hy, cell - sc(4), cell - sc(4), sc(4), rgba(tc.r, tc.g, tc.b, 0.85f));
            const char* glyph = "X";
            switch (r.reason) {
            case RoundEndReason::BombExploded: glyph = "B"; break;
            case RoundEndReason::BombDefused: glyph = "D"; break;
            case RoundEndReason::TimeExpired: glyph = "T"; break;
            default: break;
            }
            text(glyph, hx, hy, cell - sc(4), cell - sc(4), tfSmall_, rgba(0, 0, 0, 0.85f), DWRITE_TEXT_ALIGNMENT_CENTER);
            hx += cell;
        }
    }
    if (s.phase != Phase::MatchOver) {
        const std::string lbKey = activeBinds_ ? keyName(activeBinds_->key(BindAction::Scoreboard)) : "TAB";
        const std::string hint = (toggleMode ? "Press " : "Release ") + lbKey + (toggleMode ? " or Esc to close" : " to close");
        text(hint, px + sc(28), py + ph - sc(30), pw - sc(56), sc(22), tfSmall_, kFaintHud, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
}

void Renderer::drawMatchOver(const GameState& s, POINT mouse, bool watchAi) {
    float W = float(width_);
    const Player* local = humanPlayer(s);
    const bool aiView = watchAi || !local;
    bool won = local && local->team == s.matchWinner && !s.matchDraw;
    const float pw = sc(640), ph = sc(190);
    const float px = W * 0.5f - pw * 0.5f, py = sc(12);
    glass(px, py, pw, ph, sc(14), 0.92f);
    const D2D1_COLOR_F wc = s.matchDraw ? kAmber : (aiView ? teamColor(s.matchWinner) : (won ? kGreen : kRed));
    fillRound(px + pw * 0.5f - sc(40), py + sc(14), sc(80), sc(4), sc(2), wc);
    std::string title;
    if (s.matchDraw) title = "DRAW";
    else if (aiView) title = std::string(teamName(s.matchWinner)) + " WINS";
    else title = won ? "VICTORY" : "DEFEAT";
    text(title, px, py + sc(14), pw, sc(70), tfHuge_, wc, DWRITE_TEXT_ALIGNMENT_CENTER);
    char buf[128];
    if (s.mode == GameMode::Versus) {
        const RoundEndReason why = s.roundHistory.empty() ? RoundEndReason::None : s.roundHistory.back().reason;
        const char* unit = s.versus.objective == Objective::Flag ? "captures"
                         : s.versus.objective == Objective::Bomb ? "rounds"
                         : s.versus.objective == Objective::GunGame ? "tiers"
                                                                    : "points";
        const char* how = why == RoundEndReason::TimeExpired ? "Time ran out  \xC2\xB7  " : "";
        if (s.matchDraw) std::snprintf(buf, sizeof(buf), "%sLevel at %d %s each", how, s.scoreT, unit);
        else {
            const bool tWon = s.matchWinner == Team::T; // (the winner's score first: running out of lives can beat a lead)
            std::snprintf(buf, sizeof(buf), "%s%s wins  %d - %d %s", how, teamName(s.matchWinner), tWon ? s.scoreT : s.scoreCT,
                          tWon ? s.scoreCT : s.scoreT, unit);
        }
    } else {
        std::snprintf(buf, sizeof(buf), "%s wins  %d - %d", teamName(s.matchWinner), std::max(s.scoreT, s.scoreCT),
                      std::min(s.scoreT, s.scoreCT));
    }
    text(buf, px, py + sc(80), pw, sc(34), tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
    const float bw = sc(260), bh = sc(52), gap = sc(16);
    const float bx = px + pw * 0.5f - bw - gap * 0.5f, by = py + ph - bh - sc(18);
    menuButton(bx, by, bw, bh, aiView ? "WATCH AGAIN" : "PLAY AGAIN", {UiAction::RestartMatch, 0}, mouse, 1, tfMed_);
    menuButton(bx + bw + gap, by, bw, bh, "MAIN MENU", {UiAction::ReturnToMenu, 0}, mouse, 0, tfMed_);
}

void Renderer::drawPauseMenu(const UiSettings& settings, bool muted, bool editorTest, POINT mouse, bool netClient,
                             int settingsTab, bool fromMainMenu, int rebindAction, float keybindScroll,
                             const std::string& levelName, const std::string& botBrainSummary) {
    const float W = float(width_), H = float(height_);
    // When editing Menu Design from the Main Menu, dock a sleek compact panel to the far left with no dimming over the
    // right side so both menu players, their weapons/wraps, and the live backdrop stay completely unobstructed.
    const bool dockLeft = fromMainMenu && settingsTab == 3;
    const float pw = dockLeft ? sc(636) : sc(1080);
    const float ph = dockLeft ? std::min(H - sc(32), sc(716)) : sc(740);
    const float px = dockLeft ? sc(16) : (W * 0.5f - pw * 0.5f);
    const float py = H * 0.5f - ph * 0.5f;
    if (dockLeft) {
        // Click-and-drag area over the open right-hand 3D stage to move characters directly on screen.
        const float stageX = px + pw + sc(8);
        if (W > stageX) {
            clickTargets_.push_back({stageX, 0.0f, W - stageX, H, {UiAction::MenuStageDrag, 0}});
            const float hintW = sc(390), hintH = sc(30);
            const float hintX = W - hintW - sc(18), hintY = H - hintH - sc(16);
            fillRound(hintX, hintY, hintW, hintH, sc(7), rgba(0.014f, 0.017f, 0.021f, 0.80f));
            strokeRound(hintX + 0.5f, hintY + 0.5f, hintW - 1.0f, hintH - 1.0f, sc(7), rgba(1, 1, 1, 0.14f));
            text("DRAG CHARACTER TO MOVE  \xC2\xB7  SCROLL FOR DEPTH", hintX, hintY, hintW, hintH, tfSmall_, kDim,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        fillGradient(0, 0, px + pw + sc(80), H, rgba(0.008f, 0.010f, 0.012f, 0.45f), rgba(0.008f, 0.010f, 0.012f, 0.0f), false);
    } else {
        fillRect(0, 0, W, H, rgba(0.008f, 0.010f, 0.012f, 0.80f));
        fillGradient(0, 0, W, H * 0.5f, rgba(0.0f, 0.0f, 0.0f, 0.30f), rgba(0.0f, 0.0f, 0.0f, 0.0f), true);
    }
    glass(px, py, pw, ph, sc(14), dockLeft ? 0.90f : 0.94f);

    float rx, rw, tabsY, ryStart;
    if (dockLeft) {
        // Compact header bar across the top of the far-left Menu Design panel.
        const float hx = px + sc(18);
        fillRect(hx, py + sc(14), sc(36), sc(3), kAmber);
        fillRect(hx + sc(40), py + sc(14), sc(12), sc(3), kCyan);
        text("MENU DESIGN", hx - sc(1), py + sc(20), sc(260), sc(34), tfLarge_, kWhite);
        text("Esc to close", hx + sc(268), py + sc(28), sc(120), sc(22), tfSmall_, kFaintHud);
        menuButton(px + pw - sc(18) - sc(144), py + sc(18), sc(144), sc(36), "BACK TO MENU", {UiAction::CloseSettings, 0}, mouse, 1, tfSmall_);
        rx = px + sc(18);
        rw = pw - sc(36);
        tabsY = py + sc(64);
        ryStart = py + sc(112);
    } else {
        // Left: the title and navigation buttons.
        const float lx = px + sc(38), lw = sc(300);
        fillRect(lx, py + sc(36), sc(48), sc(4), kAmber);
        fillRect(lx + sc(54), py + sc(36), sc(14), sc(4), kCyan);
        text(fromMainMenu ? "SETTINGS" : "PAUSED", lx - sc(2), py + sc(46), lw, sc(68), tfHuge_, kWhite);
        text(fromMainMenu ? "Esc to close" : "Esc to resume", lx, py + sc(114), lw, sc(24), tfSmall_, kFaintHud);
        float y = py + sc(162);
        if (fromMainMenu) {
            menuButton(lx, y, lw, sc(62), "BACK TO MENU", {UiAction::CloseSettings, 0}, mouse, 1, tfLarge_);
            y += sc(62) + sc(22);
        } else {
            menuButton(lx, y, lw, sc(62), "RESUME", {UiAction::ResumeGame, 0}, mouse, 1, tfLarge_);
            y += sc(62) + sc(22);
            if (!netClient) {
                menuButton(lx, y, lw, sc(50), "RESTART MATCH", {UiAction::RestartMatch, 0}, mouse, 0, tfMed_);
                y += sc(50) + sc(10);
            }
            menuButton(lx, y, lw, sc(50), editorTest ? "BACK TO EDITOR" : "MAIN MENU", {UiAction::ReturnToMenu, 0}, mouse, 0, tfMed_);
            y += sc(50) + sc(10);
            menuButton(lx, y, lw, sc(50), "QUIT TO DESKTOP", {UiAction::QuitGame, 0}, mouse, 0, tfMed_);
            y += sc(50) + sc(18);
        }
        // GPU hardware badge on the left sidebar so players can see their graphics card and live MSAA/Shadow tier.
        if (!gpuName_.empty()) {
            const float gy = py + ph - sc(124);
            fillRound(lx, gy, lw, sc(86), sc(10), rgba(1, 1, 1, 0.045f));
            strokeRound(lx + 0.5f, gy + 0.5f, lw - 1, sc(86) - 1, sc(10), kEdge);
            text("GRAPHICS ADAPTER", lx + sc(14), gy + sc(10), lw - sc(28), sc(18), tfSmall_, kFaintHud);
            text(gpuName_, lx + sc(14), gy + sc(30), lw - sc(28), sc(24), tfSmall_, kWhite);
            char ginfo[96];
            std::snprintf(ginfo, sizeof(ginfo), "%d MB VRAM  \xC2\xB7  %dx%d  \xC2\xB7  %ux MSAA", gpuVramMb_, sceneW_, sceneH_, msaaSamples_);
            text(ginfo, lx + sc(14), gy + sc(56), lw - sc(28), sc(20), tfSmall_, kCyan);
        }
        fillRect(px + sc(374), py + sc(34), sc(1), ph - sc(68), kEdge);

        rx = px + sc(404);
        rw = pw - sc(404) - sc(36);
        tabsY = py + sc(28);
        ryStart = py + sc(84);
    }

    // Tabbed settings (GRAPHICS | CONTROLS | GAME & AUDIO | MENU DESIGN).
    const float tabGap = sc(6), tabW = (rw - tabGap * 3.0f) / 4.0f;
    const float tabH = dockLeft ? sc(36) : sc(42);
    menuButton(rx, tabsY, tabW, tabH, "GRAPHICS", {UiAction::SettingsTab, 1}, mouse, settingsTab == 1 ? 2 : 0, tfSmall_);
    menuButton(rx + (tabW + tabGap), tabsY, tabW, tabH, "CONTROLS", {UiAction::SettingsTab, 2}, mouse, settingsTab == 2 ? 2 : 0, tfSmall_);
    menuButton(rx + (tabW + tabGap) * 2.0f, tabsY, tabW, tabH, "GAME & AUDIO", {UiAction::SettingsTab, 0}, mouse, settingsTab == 0 ? 2 : 0,
               tfSmall_);
    menuButton(rx + (tabW + tabGap) * 3.0f, tabsY, tabW, tabH, "MENU DESIGN", {UiAction::SettingsTab, 3}, mouse, settingsTab == 3 ? 2 : 0,
               tfSmall_);

    const float rowH = (settingsTab == 1) ? sc(33.5f) : sc(48), gap = (settingsTab == 1) ? sc(3.0f) : sc(7);
    float ry = ryStart;
    const float re = rx + rw - sc(10);
    const float bsz = sc(34);
    const float valW = sc(170);
    const float plusX = re - bsz, valX = plusX - sc(8) - valW, minusX = valX - sc(8) - bsz;
    char buf[64];
    auto rowBg = [&](bool hover) {
        fillRound(rx, ry, rw, rowH, sc(8), hover ? rgba(1, 1, 1, 0.08f) : rgba(1, 1, 1, 0.035f));
    };
    auto stepper = [&](const char* label, const std::string& value, float bar, UiAction down, UiAction up) {
        rowBg(false);
        text(label, rx + sc(18), ry, sc(240), rowH, tfBody_, kWhite);
        menuButton(minusX, ry + (rowH - bsz) * 0.5f, bsz, bsz, "\xE2\x88\x92", down, mouse, 0, tfMed_);
        menuButton(plusX, ry + (rowH - bsz) * 0.5f, bsz, bsz, "+", up, mouse, 0, tfMed_);
        if (bar >= 0.0f) {
            const float bw = valW - sc(58), by = ry + rowH * 0.5f - sc(3);
            fillRound(valX + sc(4), by, bw, sc(6), sc(3), rgba(1, 1, 1, 0.12f));
            if (bar > 0.0f) fillRound(valX + sc(4), by, std::max(sc(6), bw * clampf(bar, 0.0f, 1.0f)), sc(6), sc(3), kAmber);
            text(value, valX + bw + sc(8), ry, valW - bw - sc(8), rowH, tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
        } else {
            text(value, valX, ry, valW, rowH, tfMed_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        ry += rowH + gap;
    };
    auto toggle = [&](const char* label, const char* value, bool on, UiAction action) {
        const bool hover = mouse.x >= rx && mouse.x <= rx + rw && mouse.y >= ry && mouse.y <= ry + rowH;
        rowBg(hover);
        text(label, rx + sc(18), ry, sc(300), rowH, tfBody_, kWhite);
        const float vw = std::max(sc(96), textWidth(value, tfBody_) + sc(28)), vh = std::min(sc(28), rowH - sc(7));
        const float vx = re - vw, vy = ry + (rowH - vh) * 0.5f;
        fillRound(vx, vy, vw, vh, vh * 0.5f, on ? rgba(0.98f, 0.64f, 0.16f, 0.22f) : rgba(1, 1, 1, 0.08f));
        strokeRound(vx + 0.5f, vy + 0.5f, vw - 1, vh - 1, vh * 0.5f, on ? kAmber : rgba(1, 1, 1, 0.25f));
        text(value, vx, vy, vw, vh, tfBody_, on ? rgba(1.0f, 0.86f, 0.62f) : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        clickTargets_.push_back({rx, ry, rw, rowH, action});
        ry += rowH + gap;
    };

    if (settingsTab == 1) {
        static const char* kPresets[] = {"LOW", "MEDIUM", "HIGH", "ULTRA (HIGH-END GPU)"};
        const char* pName = (settings.graphicsPreset >= 0 && settings.graphicsPreset <= 3) ? kPresets[settings.graphicsPreset] : "CUSTOM";
        toggle("Quality preset", pName, settings.graphicsPreset >= 2, {UiAction::CyclePreset, 0});

        if (settings.renderScale > 0)
            std::snprintf(buf, sizeof(buf), settings.renderScale > 100 ? "%d%% SSAA" : "%d%%", settings.renderScale);
        else
            std::snprintf(buf, sizeof(buf), "AUTO (%d%%)", static_cast<int>(std::lround(autoSceneScale() * 100.0f)));
        toggle("Resolution scale", buf, settings.renderScale >= 100 || settings.renderScale <= 0, {UiAction::CycleRenderScale, 0});

        if (msaaSamples_ <= 1) std::snprintf(buf, sizeof(buf), "OFF");
        else std::snprintf(buf, sizeof(buf), "%ux MSAA", msaaSamples_);
        toggle("Anti-aliasing", buf, msaaSamples_ >= 4, {UiAction::CycleMsaa, 0});

        static const char* kShadows[] = {"OFF", "MEDIUM (1K / 8-TAP)", "HIGH (2K / 12-TAP)", "ULTRA (4K / 16-TAP)"};
        toggle("Shadow quality", kShadows[std::clamp(settings.shadowQuality, 0, 3)], settings.shadowQuality >= 2, {UiAction::CycleShadows, 0});

        static const char* kSsao[] = {"OFF", "HIGH (HALF-RES)", "ULTRA (FULL-RES HBAO)"};
        const int aoIdx = settings.ssao ? std::clamp(settings.ssaoQuality, 1, 2) : 0;
        toggle("Ambient occlusion", kSsao[aoIdx], aoIdx > 0, {UiAction::CycleSsao, 0});

        if (settings.anisotropy <= 1) std::snprintf(buf, sizeof(buf), "OFF");
        else std::snprintf(buf, sizeof(buf), "%dx ANISOTROPIC", settings.anisotropy);
        toggle("Texture filtering", buf, settings.anisotropy >= 8, {UiAction::CycleAniso, 0});

        static const char* kBloom[] = {"OFF", "STANDARD", "CINEMATIC HDR"};
        toggle("Bloom & post-FX", kBloom[std::clamp(settings.bloomQuality, 0, 2)], settings.bloomQuality > 0, {UiAction::CycleBloom, 0});

        static const char* kSharp[] = {"OFF", "LOW", "MEDIUM (CAS)", "HIGH (CAS)"};
        toggle("Sharpening", kSharp[std::clamp(settings.sharpen, 0, 3)], settings.sharpen > 0, {UiAction::CycleSharpen, 0});

        static const char* kFx[] = {"LOW", "MEDIUM", "HIGH", "ULTRA (SSR & MAX FX)"};
        toggle("Effects & SSR", kFx[std::clamp(settings.effectsQuality, 0, 3)], settings.effectsQuality >= 2, {UiAction::CycleEffects, 0});

        static const char* kMood[] = {"DAYLIGHT", "GOLDEN HOUR", "OVERCAST", "NIGHT OPS [F8]"};
        toggle("Lighting mood", kMood[std::clamp(settings.lightingMood, 0, 3)], settings.lightingMood > 0, {UiAction::CycleLightingMood, 0});

        static const char* kWeather[] = {"CLEAR", "RAIN & PUDDLES", "SANDSTORM", "MIST [F9]"};
        toggle("Weather", kWeather[std::clamp(settings.weather, 0, 3)], settings.weather > 0, {UiAction::CycleWeather, 0});

        toggle("Photorealism (SSGI/AgX)", settings.realismFx ? "ON" : "OFF", settings.realismFx, {UiAction::ToggleRealismFx, 0});
        toggle("Boost player contrast", settings.playerContrast ? "ON" : "OFF", settings.playerContrast, {UiAction::TogglePlayerContrast, 0});
        toggle("PiP optical scopes", settings.pipScopes ? "ON (DUAL RENDER)" : "OFF", settings.pipScopes, {UiAction::TogglePipScopes, 0});
        toggle("Gun reflections", settings.gunReflections ? "ON" : "OFF", settings.gunReflections, {UiAction::ToggleGunReflections, 0});
        toggle("Comic Mall style", settings.comicPencilArt ? "PENCIL ART" : "COLOR", settings.comicPencilArt,
               {UiAction::ToggleComicPencilArt, 0});
        toggle("VSync", settings.vsync ? "ON" : "OFF", settings.vsync, {UiAction::ToggleVsync, 0});
        toggle("FPS counter", settings.showFps ? "ON" : "OFF", settings.showFps, {UiAction::ToggleFps, 0});
    } else if (settingsTab == 2) {
        // ---- Native XInput Controller strip cleanly above the scrollable Keyboard/Mouse bindings ----
        const float gpY = py + sc(84);
        const float gpH = sc(96);
        fillRound(rx, gpY, rw, gpH, sc(9), rgba(0.03f, 0.045f, 0.065f, 0.78f));
        strokeRound(rx + 0.5f, gpY + 0.5f, rw - 1, gpH - 1, sc(9),
                    gamepadConnected_ ? rgba(0.28f, 0.94f, 0.58f, 0.65f) : rgba(0.28f, 0.84f, 1.0f, 0.30f));
        fillRound(rx, gpY + sc(10), sc(4), gpH - sc(20), sc(2), gamepadConnected_ ? kGreen : kCyan);
        text("XINPUT CONTROLLER (XBOX / GAMEPAD)", rx + sc(16), gpY + sc(8), rw - sc(180), sc(20), tfSmall_, kWhite);
        const char* gpSt = gamepadConnected_ ? "CONNECTED" : "PLUG & PLAY";
        const D2D1_COLOR_F gpCol = gamepadConnected_ ? kGreen : kCyan;
        fillRound(rx + rw - sc(118), gpY + sc(8), sc(104), sc(20), sc(4), rgba(gpCol.r * 0.2f, gpCol.g * 0.2f, gpCol.b * 0.2f, 0.85f));
        text(gpSt, rx + rw - sc(118), gpY + sc(8), sc(104), sc(20), tfTiny_, gpCol, DWRITE_TEXT_ALIGNMENT_CENTER);

        // 3 compact inline controls: Look Sens stepper, Aim Assist toggle, Rumble toggle
        const float cy = gpY + sc(34), ch = sc(30);
        const float segW = (rw - sc(40)) / 3.0f;
        // 1) Look Sens
        {
            const float sx = rx + sc(14);
            text("LOOK", sx, cy, sc(46), ch, tfTiny_, kDim);
            menuButton(sx + sc(44), cy, sc(26), ch, "-", {UiAction::CtrlSensDown, 0}, mouse, 0, tfSmall_);
            char cs[24];
            std::snprintf(cs, sizeof(cs), "%.2fx", settings.controllerSens);
            text(cs, sx + sc(72), cy, sc(50), ch, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            menuButton(sx + sc(124), cy, sc(26), ch, "+", {UiAction::CtrlSensUp, 0}, mouse, 0, tfSmall_);
        }
        // 2) Aim Assist
        {
            const float sx = rx + sc(16) + segW;
            const std::string lbl = std::string("AIM ASSIST: ") + (settings.controllerAimAssist ? "ON" : "OFF");
            menuButton(sx, cy, segW - sc(8), ch, lbl.c_str(), {UiAction::ToggleCtrlAimAssist, 0}, mouse,
                       settings.controllerAimAssist ? 2 : 0, tfTiny_);
        }
        // 3) Haptic Rumble
        {
            const float sx = rx + sc(18) + segW * 2.0f;
            const std::string lbl = std::string("RUMBLE: ") + (settings.controllerVibration ? "ON" : "OFF");
            menuButton(sx, cy, segW - sc(8), ch, lbl.c_str(), {UiAction::ToggleCtrlVibration, 0}, mouse,
                       settings.controllerVibration ? 2 : 0, tfTiny_);
        }
        text("LT/RT: Aim/Fire  \xC2\xB7  A: Jump  \xC2\xB7  B: Crouch/Prone  \xC2\xB7  X: Reload/Use  \xC2\xB7  Y: Swap  \xC2\xB7  LB/RB: Gear  \xC2\xB7  D-Pad: Streaks/Squad",
             rx + sc(16), gpY + sc(70), rw - sc(32), sc(20), tfTiny_, kDim);

        // Scrollable Keybindings Editor (keyboard + mouse buttons, auto-swaps conflicts, persisted in settings.txt).
        const float listY = gpY + gpH + sc(10);
        const float listH = std::max(sc(120), ph - (listY - py) - sc(74));
        const float listW = rw - sc(16);
        keybindListRect_ = {rx, listY, rw, listH, {}};

        const float kbHdrH = sc(24), kbRowH = sc(40), kbGap = sc(5);
        float totalH = 0.0f;
        const char* prevGroup = nullptr;
        for (int i = 0; i < kBindCount; ++i) {
            if (!prevGroup || std::strcmp(prevGroup, kBindMeta[i].group) != 0) {
                if (prevGroup) totalH += sc(10);
                totalH += kbHdrH + sc(4);
                prevGroup = kBindMeta[i].group;
            }
            totalH += kbRowH + kbGap;
        }
        keybindMaxScroll_ = std::max(0.0f, totalH - listH);
        const float scroll = clampf(keybindScroll, 0.0f, keybindMaxScroll_);

        d2dRt_->PushAxisAlignedClip(D2D1::RectF(rx, listY, rx + rw, listY + listH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        float curY = listY - scroll;
        prevGroup = nullptr;
        const bool inList = mouse.x >= rx && mouse.x <= rx + listW && mouse.y >= listY && mouse.y <= listY + listH;
        for (int i = 0; i < kBindCount; ++i) {
            const BindMeta& bm = kBindMeta[i];
            if (!prevGroup || std::strcmp(prevGroup, bm.group) != 0) {
                if (prevGroup) curY += sc(10);
                if (curY + kbHdrH >= listY && curY <= listY + listH) {
                    fillRect(rx + sc(4), curY + sc(9), sc(14), sc(2.5f), kAmber);
                    text(bm.group, rx + sc(24), curY, listW - sc(24), kbHdrH, tfSmall_, kAmber);
                }
                curY += kbHdrH + sc(4);
                prevGroup = bm.group;
            }
            const bool vis = curY + kbRowH >= listY && curY <= listY + listH;
            if (vis) {
                const bool listening = (rebindAction == i);
                const bool hover = inList && mouse.y >= curY && mouse.y <= curY + kbRowH;
                const D2D1_COLOR_F bg = listening ? rgba(0.98f, 0.64f, 0.16f, 0.20f)
                                      : hover     ? rgba(1, 1, 1, 0.085f)
                                                  : rgba(1, 1, 1, 0.035f);
                fillRound(rx, curY, listW, kbRowH, sc(7), bg);
                if (listening) strokeRound(rx + 0.5f, curY + 0.5f, listW - 1, kbRowH - 1, sc(7), kAmber, sc(1.5f));
                text(bm.label, rx + sc(16), curY, sc(320), kbRowH, tfBody_, listening ? kAmber : kWhite);

                const int boundVk = settings.binds.keys[i];
                const bool custom = boundVk != bm.defaultVk;
                const std::string pillTxt = listening ? "PRESS ANY KEY..." : keyName(boundVk);
                const float pillW = std::max(sc(96), textWidth(pillTxt, tfSmall_) + sc(28));
                const float pillH = sc(26);
                const float pillX = rx + listW - sc(10) - pillW;
                const float pillY = curY + (kbRowH - pillH) * 0.5f;
                const D2D1_COLOR_F pBg = listening ? rgba(0.98f, 0.64f, 0.16f, 0.32f)
                                       : custom    ? rgba(0.30f, 0.82f, 1.0f, 0.16f)
                                                   : rgba(1, 1, 1, 0.09f);
                const D2D1_COLOR_F pEd = listening ? kAmber : custom ? kCyan : rgba(1, 1, 1, 0.30f);
                const D2D1_COLOR_F pTx = listening ? kWhite : custom ? kCyan : kWhite;
                fillRound(pillX, pillY, pillW, pillH, sc(6), pBg);
                strokeRound(pillX + 0.5f, pillY + 0.5f, pillW - 1, pillH - 1, sc(6), pEd);
                text(pillTxt, pillX, pillY, pillW, pillH, tfSmall_, pTx, DWRITE_TEXT_ALIGNMENT_CENTER);

                const float cy0 = std::max(curY, listY), cy1 = std::min(curY + kbRowH, listY + listH);
                if (cy1 > cy0) clickTargets_.push_back({rx, cy0, listW, cy1 - cy0, {UiAction::StartRebind, i}});
            }
            curY += kbRowH + kbGap;
        }
        d2dRt_->PopAxisAlignedClip();

        // Scrollbar along the right edge of the Controls list.
        if (keybindMaxScroll_ > 1.0f) {
            const float sbX = rx + rw - sc(6), sbW = sc(4);
            fillRound(sbX, listY, sbW, listH, sbW * 0.5f, rgba(1, 1, 1, 0.08f));
            const float thumbH = std::max(sc(34), listH * (listH / totalH));
            const float thumbY = listY + (listH - thumbH) * (scroll / keybindMaxScroll_);
            fillRound(sbX, thumbY, sbW, thumbH, sbW * 0.5f, rgba(0.98f, 0.64f, 0.16f, 0.72f));
        }

        // Bottom hint & Reset Defaults button.
        const float footY = py + ph - sc(56);
        fillRect(rx, footY - sc(10), rw, 1.0f, kEdge);
        const char* hint = rebindAction >= 0
                               ? "Press any key or mouse button  \xC2\xB7  Esc to cancel"
                               : "Click to rebind  \xC2\xB7  Scroll list  \xC2\xB7  Conflicts swap";
        text(hint, rx + sc(4), footY, rw - sc(184), sc(36), tfSmall_, rebindAction >= 0 ? kAmber : kFaintHud);
        menuButton(rx + rw - sc(172), footY, sc(172), sc(36), "RESET DEFAULTS", {UiAction::ResetKeybinds, 0}, mouse, 0, tfSmall_);
    } else if (settingsTab == 3) {
        // ---- Menu Design: Independent Menu Players, Weapons, Wraps, Poses, Rotation, Screen Position & Custom Backdrop ----
        const float mRowH = sc(31), mGap = sc(3.5f), mBsz = sc(25);
        auto mRowBg = [&]() { fillRound(rx, ry, rw, mRowH, sc(7), rgba(1, 1, 1, 0.035f)); };
        auto subHead = [&](const char* hdr) {
            fillRect(rx + sc(4), ry + sc(6), sc(14), sc(2.5f), kAmber);
            text(hdr, rx + sc(24), ry, rw - sc(24), sc(17), tfSmall_, kAmber);
            ry += sc(19);
        };
        auto cycleStep = [&](const char* label, const std::string& val, UiAction prevAct, UiAction nextAct) {
            mRowBg();
            text(label, rx + sc(14), ry, sc(165), mRowH, tfSmall_, kWhite);
            const float vw2 = dockLeft ? sc(224) : sc(250);
            const float px2 = re - mBsz;
            const float vx2 = px2 - sc(6) - vw2;
            const float mx2 = vx2 - sc(6) - mBsz;
            menuButton(mx2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, "<", prevAct, mouse, 0, tfSmall_);
            menuButton(px2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, ">", nextAct, mouse, 0, tfSmall_);
            text(val, vx2, ry, vw2, mRowH, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            ry += mRowH + mGap;
        };
        auto poseYawRow = [&](int poseIdx, int yawDeg, UiAction poseAct, UiAction yawPrev, UiAction yawNext) {
            static const char* kPoseNames[4] = {"STANDING", "CROUCH", "AIMING", "HIDDEN"};
            mRowBg();
            text("Pose / Angle", rx + sc(14), ry, sc(112), mRowH, tfSmall_, kWhite);
            const float px2 = re - mBsz;
            const float angW = dockLeft ? sc(54) : sc(64);
            const float angX = px2 - sc(4) - angW;
            const float mx2 = angX - sc(4) - mBsz;
            menuButton(mx2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, "<", yawPrev, mouse, 0, tfSmall_);
            menuButton(px2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, ">", yawNext, mouse, 0, tfSmall_);
            std::snprintf(buf, sizeof(buf), "%+d\xC2\xB0", yawDeg);
            text(buf, angX, ry, angW, mRowH, tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            // Compact 4-button pose bar
            const float poseX = rx + (dockLeft ? sc(130) : sc(170)), poseAvail = mx2 - poseX - sc(10);
            const float pGap = sc(4), pW = (poseAvail - pGap * 3.0f) / 4.0f;
            const int curPose = std::clamp(poseIdx, 0, 3);
            for (int pi = 0; pi < 4; ++pi) {
                menuButton(poseX + pi * (pW + pGap), ry + (mRowH - mBsz) * 0.5f, pW, mBsz, kPoseNames[pi],
                           {poseAct.type, pi}, mouse, curPose == pi ? 2 : 0, tfSmall_);
            }
            ry += mRowH + mGap;
        };
        auto posRow = [&](float posX, float posY, float posZ, UiAction::Type ax, UiAction::Type ay, UiAction::Type az) {
            mRowBg();
            text("Position", rx + sc(14), ry, sc(96), mRowH, tfSmall_, kWhite);
            const float gx0 = rx + sc(118);
            const float gGap = sc(10);
            const float gW = (re - gx0 - gGap * 2.0f) / 3.0f;
            const struct { const char* tag; float v; UiAction::Type act; } axes[3] = {
                {"X", posX, ax}, {"Y", posY, ay}, {"Z", posZ, az}
            };
            for (int ai = 0; ai < 3; ++ai) {
                const float gx = gx0 + ai * (gW + gGap);
                text(axes[ai].tag, gx, ry, sc(16), mRowH, tfSmall_, kAmber);
                const float lx = gx + sc(18);
                const float rx2 = gx + gW - mBsz;
                const float vx = lx + mBsz + sc(2);
                const float vw = std::max(sc(32), rx2 - vx - sc(2));
                menuButton(lx, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, "<", {axes[ai].act, -1}, mouse, 0, tfSmall_);
                menuButton(rx2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, ">", {axes[ai].act, 1}, mouse, 0, tfSmall_);
                std::snprintf(buf, sizeof(buf), "%+.1f", axes[ai].v);
                text(buf, vx, ry, vw, mRowH, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            ry += mRowH + mGap;
        };
        auto compactBar = [&](const char* label, const std::string& val, float frac, UiAction down, UiAction up) {
            mRowBg();
            text(label, rx + sc(14), ry, sc(195), mRowH, tfSmall_, kWhite);
            const float px2 = re - mBsz;
            const float vW2 = sc(170);
            const float vx2 = px2 - sc(6) - vW2;
            const float mx2 = vx2 - sc(6) - mBsz;
            menuButton(mx2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, "\xE2\x88\x92", down, mouse, 0, tfSmall_);
            menuButton(px2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, "+", up, mouse, 0, tfSmall_);
            const float bw = vW2 - sc(52), by = ry + mRowH * 0.5f - sc(3);
            fillRound(vx2 + sc(4), by, bw, sc(6), sc(3), rgba(1, 1, 1, 0.12f));
            if (frac > 0.0f) fillRound(vx2 + sc(4), by, std::max(sc(6), bw * clampf(frac, 0.0f, 1.0f)), sc(6), sc(3), kAmber);
            text(val, vx2 + bw + sc(6), ry, vW2 - bw - sc(6), mRowH, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
            ry += mRowH + mGap;
        };
        auto opLabel = [](int globalIdx, bool isFront) -> std::string {
            Team s = Team::T;
            int idx = 0;
            resolveMenuOperator(globalIdx, isFront, s, idx);
            return std::string(operatorDef(s, idx).name) + (s == Team::T ? " (A)" : " (B)");
        };
        auto gunLabel = [](WeaponId w) -> std::string {
            return w == WeaponId::None ? std::string("UNARMED") : std::string(getWeaponSpec(w).name);
        };

        subHead("REAR MENU PLAYER");
        cycleStep("Character", opLabel(settings.menuHeroRear, false), {UiAction::MenuHeroRear, -1}, {UiAction::MenuHeroRear, 1});
        cycleStep("Weapon", gunLabel(settings.menuRearWeapon), {UiAction::MenuRearWeapon, -1}, {UiAction::MenuRearWeapon, 1});
        cycleStep("Weapon wrap / skin", finishLabel(std::max(0, settings.menuRearSkin), settings.wraps),
                  {UiAction::MenuRearSkin, -1}, {UiAction::MenuRearSkin, 1});
        poseYawRow(settings.menuRearPose, settings.menuRearYaw, {UiAction::MenuRearPose, 0},
                   {UiAction::MenuRearYaw, -15}, {UiAction::MenuRearYaw, 15});
        posRow(settings.menuRearPosX, settings.menuRearPosY, settings.menuRearPosZ,
               UiAction::MenuRearPosX, UiAction::MenuRearPosY, UiAction::MenuRearPosZ);

        ry += sc(4);
        subHead("FRONT MENU PLAYER");
        cycleStep("Character", opLabel(settings.menuHeroFront, true), {UiAction::MenuHeroFront, -1}, {UiAction::MenuHeroFront, 1});
        cycleStep("Weapon", gunLabel(settings.menuFrontWeapon), {UiAction::MenuFrontWeapon, -1}, {UiAction::MenuFrontWeapon, 1});
        cycleStep("Weapon wrap / skin", finishLabel(std::max(0, settings.menuFrontSkin), settings.wraps),
                  {UiAction::MenuFrontSkin, -1}, {UiAction::MenuFrontSkin, 1});
        poseYawRow(settings.menuFrontPose, settings.menuFrontYaw, {UiAction::MenuFrontPose, 0},
                   {UiAction::MenuFrontYaw, -15}, {UiAction::MenuFrontYaw, 15});
        posRow(settings.menuFrontPosX, settings.menuFrontPosY, settings.menuFrontPosZ,
               UiAction::MenuFrontPosX, UiAction::MenuFrontPosY, UiAction::MenuFrontPosZ);

        ry += sc(4);
        subHead("BACKGROUND IMAGE, BLUR & DARKNESS");
        {
            mRowBg();
            text("Background image", rx + sc(14), ry, sc(150), mRowH, tfSmall_, kWhite);
            std::string bgLabel = "DEFAULT BATTLEFIELD";
            if (!settings.menuBgPath.empty()) {
                size_t sl = settings.menuBgPath.find_last_of("\\/");
                bgLabel = sl == std::string::npos ? settings.menuBgPath : settings.menuBgPath.substr(sl + 1);
            }
            const float bgTextX = rx + sc(172);
            const float bgBtnLeft = re - sc(216);
            const float bgMaxW = std::max(sc(60), bgBtnLeft - bgTextX - sc(10));
            // Clip long filenames cleanly with an ellipsis so they never overlap the CHOOSE IMAGE / DEFAULT buttons.
            if (textWidth(bgLabel, tfSmall_) > bgMaxW) {
                while (bgLabel.size() > 4 && textWidth(bgLabel + "...", tfSmall_) > bgMaxW) bgLabel.pop_back();
                bgLabel += "...";
            }
            text(bgLabel, bgTextX, ry, bgMaxW, mRowH, tfSmall_, kDim);
            menuButton(bgBtnLeft, ry + (mRowH - mBsz) * 0.5f, sc(126), mBsz, "CHOOSE IMAGE", {UiAction::MenuBgPick, 0}, mouse, 2, tfSmall_);
            menuButton(re - sc(82), ry + (mRowH - mBsz) * 0.5f, sc(82), mBsz, "DEFAULT", {UiAction::MenuBgReset, 0}, mouse, 0, tfSmall_,
                       !settings.menuBgPath.empty());
            ry += mRowH + mGap;
        }
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(clampf(settings.menuBgBlur, 0.0f, 1.0f) * 100.0f)));
        compactBar("Background blur", buf, clampf(settings.menuBgBlur, 0.0f, 1.0f), {UiAction::MenuBgBlur, -1}, {UiAction::MenuBgBlur, 1});

        const float darkNorm = clampf(settings.menuBgDarkness / 0.90f, 0.0f, 1.0f);
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(clampf(settings.menuBgDarkness, 0.0f, 0.90f) * 100.0f)));
        compactBar("Background darkness", buf, darkNorm, {UiAction::MenuBgDark, -1}, {UiAction::MenuBgDark, 1});

        const float footY = py + ph - sc(48);
        fillRect(rx, footY - sc(8), rw, 1.0f, kEdge);
        const float resetW = dockLeft ? sc(168) : sc(188);
        text(dockLeft ? "Players & weapons stay locked independently"
                      : "Menu players & weapons stay fixed when you change your playable operator",
             rx + sc(4), footY, rw - resetW - sc(12), sc(34), tfSmall_, kFaintHud);
        menuButton(rx + rw - resetW, footY, resetW, sc(34), "RESET MENU DESIGN", {UiAction::MenuDesignReset, 0}, mouse, 0, tfSmall_);
    } else {
        const float gRowH = sc(33), gGap = sc(3.5f), gBsz = sc(25);
        auto gStepper = [&](const char* label, const std::string& value, float bar, UiAction down, UiAction up) {
            fillRound(rx, ry, rw, gRowH, sc(7), rgba(1, 1, 1, 0.035f));
            text(label, rx + sc(16), ry, sc(240), gRowH, tfBody_, kWhite);
            const float px2 = re - gBsz, vx2 = px2 - sc(8) - valW, mx2 = vx2 - sc(8) - gBsz;
            menuButton(mx2, ry + (gRowH - gBsz) * 0.5f, gBsz, gBsz, "\xE2\x88\x92", down, mouse, 0, tfMed_);
            menuButton(px2, ry + (gRowH - gBsz) * 0.5f, gBsz, gBsz, "+", up, mouse, 0, tfMed_);
            if (bar >= 0.0f) {
                const float bw = valW - sc(58), by = ry + gRowH * 0.5f - sc(3);
                fillRound(vx2 + sc(4), by, bw, sc(6), sc(3), rgba(1, 1, 1, 0.12f));
                if (bar > 0.0f) fillRound(vx2 + sc(4), by, std::max(sc(6), bw * clampf(bar, 0.0f, 1.0f)), sc(6), sc(3), kAmber);
                text(value, vx2 + bw + sc(8), ry, valW - bw - sc(8), gRowH, tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
            } else {
                text(value, vx2, ry, valW, gRowH, tfMed_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            ry += gRowH + gGap;
        };
        auto gToggle = [&](const char* label, const char* value, bool on, UiAction action) {
            const bool hover = mouse.x >= rx && mouse.x <= rx + rw && mouse.y >= ry && mouse.y <= ry + gRowH;
            fillRound(rx, ry, rw, gRowH, sc(7), hover ? rgba(1, 1, 1, 0.08f) : rgba(1, 1, 1, 0.035f));
            text(label, rx + sc(16), ry, sc(300), gRowH, tfBody_, kWhite);
            const float vw = std::max(sc(96), textWidth(value, tfBody_) + sc(26)), vh = sc(28);
            const float vx = re - vw, vy = ry + (gRowH - vh) * 0.5f;
            fillRound(vx, vy, vw, vh, vh * 0.5f, on ? rgba(0.98f, 0.64f, 0.16f, 0.22f) : rgba(1, 1, 1, 0.08f));
            strokeRound(vx + 0.5f, vy + 0.5f, vw - 1, vh - 1, vh * 0.5f, on ? kAmber : rgba(1, 1, 1, 0.25f));
            text(value, vx, vy, vw, vh, tfBody_, on ? rgba(1.0f, 0.86f, 0.62f) : kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            clickTargets_.push_back({rx, ry, rw, gRowH, action});
            ry += gRowH + gGap;
        };
        std::snprintf(buf, sizeof(buf), "%.2f", settings.sensitivity);
        gStepper("Mouse sensitivity", buf, -1.0f, {UiAction::SensDown, 0}, {UiAction::SensUp, 0});
        const char* volNames[3] = {"Master volume", "Effects", "Interface"};
        const float volValues[3] = {settings.volume, settings.effectsVolume, settings.uiVolume};
        for (int ch = 0; ch < 3; ++ch) {
            const int pct = static_cast<int>(std::lround(volValues[ch] * 100.0f));
            const bool off = ch == 0 && (muted || pct == 0);
            if (off) std::snprintf(buf, sizeof(buf), "OFF");
            else std::snprintf(buf, sizeof(buf), "%d%%", pct);
            gStepper(volNames[ch], buf, off ? 0.0f : volValues[ch], {UiAction::Volume, ch * 2}, {UiAction::Volume, ch * 2 + 1});
        }
        gToggle("Scope", settings.scopeHold ? "TAP OR HOLD" : "TAP TO TOGGLE", settings.scopeHold, {UiAction::ToggleScopeMode, 0});
        gToggle("Leaderboard (Tab)", settings.leaderboardToggle ? "PRESS TO TOGGLE" : "HOLD", settings.leaderboardToggle,
                {UiAction::ToggleLeaderboardMode, 0});
        gToggle("Gun position", settings.centredGun ? "CENTRE" : "RIGHT", settings.centredGun, {UiAction::ToggleGunPosition, 0});
        gToggle("Corner slice", settings.cornerSlice ? "AUTO" : "OFF", settings.cornerSlice, {UiAction::ToggleCornerSlice, 0});
        gToggle("Follow recoil", settings.followRecoilCrosshair ? "ON" : "OFF", settings.followRecoilCrosshair, {UiAction::ToggleFollowRecoil, 0});
        gToggle("Teammate labels", settings.teammateLabels ? "ON" : "OFF", settings.teammateLabels, {UiAction::ToggleTeammateLabels, 0});
        gToggle("Enemy labels", settings.enemyLabels ? "ON" : "OFF", settings.enemyLabels, {UiAction::ToggleEnemyLabels, 0});

        // ---- Bot AI Skill & Per-Map Bot Training ----
        static const char* kBotSkills[4] = {"RECRUIT", "VETERAN", "ELITE", "SPEC OPS"};
        gToggle("Bot skill tier", kBotSkills[std::clamp(settings.botSkill, 0, 3)], settings.botSkill >= 2, {UiAction::CycleBotSkill, 0});
        {
            const float cardH = sc(60);
            fillRound(rx, ry, rw, cardH, sc(9), rgba(0.98f, 0.64f, 0.16f, 0.08f));
            strokeRound(rx + 0.5f, ry + 0.5f, rw - 1, cardH - 1, sc(9), rgba(0.98f, 0.64f, 0.16f, 0.35f));
            std::string mapLbl = levelName.empty() ? "ACTIVE MAP" : levelName;
            for (char& c : mapLbl) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            text("BOT MAP TRAINING  \xC2\xB7  " + mapLbl, rx + sc(16), ry + sc(6), rw - sc(244), sc(20), tfSmall_, kAmber);
            const std::string stats = botBrainSummary.empty() ? "Untrained \xE2\x80\x94 click TRAIN BOTS to teach lanes & cover"
                                                              : botBrainSummary;
            text(stats, rx + sc(16), ry + sc(28), rw - sc(244), sc(26), tfSmall_, kDim);
            menuButton(rx + rw - sc(214), ry + sc(10), sc(198), sc(40), "TRAIN BOTS (+6 RDS)", {UiAction::TrainBotsOnMap, 0}, mouse, 1, tfSmall_);
            ry += cardH + gGap;
        }
        gToggle("Gun reflections", settings.gunReflections ? "ON" : "OFF", settings.gunReflections, {UiAction::ToggleGunReflections, 0});
        gToggle("Comic Mall style", settings.comicPencilArt ? "PENCIL ART" : "COLOR", settings.comicPencilArt,
                {UiAction::ToggleComicPencilArt, 0});
        gToggle("VSync", settings.vsync ? "ON" : "OFF", settings.vsync, {UiAction::ToggleVsync, 0});
        gToggle("FPS counter", settings.showFps ? "ON" : "OFF", settings.showFps, {UiAction::ToggleFps, 0});
    }
}

// ---------------------------------------------------------------------------------------------------------
// Versus: top bar (the two scores, the clock, who is up), the objective line and markers
// ---------------------------------------------------------------------------------------------------------

void Renderer::drawVersusBar(const GameState& s) {
    const VersusState& V = s.versus;
    const float W = float(width_);
    const float cx = W * 0.5f, y = sc(44), tw = sc(116), th = sc(48), sw = sc(100), gap = sc(6);
    glass(cx - tw * 0.5f, y, tw, th, sc(12), 0.76f);
    const float t = (s.phase == Phase::Post || s.phase == Phase::MatchOver) ? 0.0f : s.phaseTime;
    const D2D1_COLOR_F tc = (s.phase == Phase::Live && t <= 30.0f) ? kRed : (s.phase == Phase::Freeze ? kAmber : kWhite);
    text(fmtTime(t), cx - tw * 0.5f, y, tw, th, tfLarge_, tc, DWRITE_TEXT_ALIGNMENT_CENTER);

    const float lx = cx - tw * 0.5f - gap - sw, rx = cx + tw * 0.5f + gap;
    // Team A on the left all match, whichever side of the bomb it is playing.
    const Team leftTeam = isTeamA(Team::T) ? Team::T : Team::CT, rightTeam = leftTeam == Team::T ? Team::CT : Team::T;
    auto counter = [&](float x, Team team) {
        const int n = team == Team::T ? s.scoreT : s.scoreCT;
        const D2D1_COLOR_F c = teamColor(team);
        fillRound(x, y, sw, th, sc(12), rgba(c.r * 0.16f, c.g * 0.16f, c.b * 0.16f, 0.80f));
        strokeRound(x + 0.5f, y + 0.5f, sw - 1, th - 1, sc(12), rgba(c.r, c.g, c.b, 0.45f));
        text(std::to_string(n), x, y - sc(5), sw, th - sc(10), tfLarge_, c, DWRITE_TEXT_ALIGNMENT_CENTER);
        text(isTeamA(team) ? "TEAM A" : "TEAM B", x, y + th - sc(21), sw, sc(18), tfSmall_, rgba(c.r, c.g, c.b, 0.8f), DWRITE_TEXT_ALIGNMENT_CENTER);
    };
    counter(lx, leftTeam);
    counter(rx, rightTeam);

    // Who is up, a pip each: full colour up, dim coming back, grey out.
    const float pipW = sc(10), pipH = sc(30), pipGap = sc(3);
    const float pipY = y + (th - pipH) * 0.5f;
    int place[2] = {0, 0};
    for (const Player& p : s.players) {
        D2D1_COLOR_F c = teamColor(p.team);
        if (!p.alive) c = p.respawnTimer >= 0.0f ? rgba(c.r * 0.35f, c.g * 0.35f, c.b * 0.35f, 0.9f) : rgba(0.18f, 0.18f, 0.2f, 0.8f);
        const int n = place[sideIndex(p.team)]++;
        const float bx = p.team == leftTeam ? lx - sc(10) - (n + 1) * (pipW + pipGap) + pipGap : rx + sw + sc(10) + n * (pipW + pipGap);
        fillRound(bx - sc(1.5f), pipY - sc(1.5f), pipW + sc(3), pipH + sc(3), sc(4), rgba(0, 0, 0, 0.5f));
        fillRound(bx, pipY, pipW, pipH, sc(3), c);
    }

    // The objective, in a pill under the bar.
    const Player* me = humanPlayer(s);
    const Team mine = me ? me->team : Team::T;
    std::string line;
    D2D1_COLOR_F lc = kDim;
    char buf[128];
    if (V.objective == Objective::Flag) {
        const TeamFlag& own = V.flags[sideIndex(mine)];
        const TeamFlag& enemy = V.flags[1 - sideIndex(mine)];
        const Player* mate = enemy.carrier >= 0 ? findPlayer(s, enemy.carrier) : nullptr;
        if (me && enemy.carrier == me->id) {
            if (enemy.captureProgress > 0.0f) {
                std::snprintf(buf, sizeof(buf), "HOLD IN CIRCLE TO CAPTURE  \xC2\xB7  %ds",
                              static_cast<int>(std::ceil(std::max(0.0f, VersusConfig::kCaptureHoldTime - enemy.captureProgress))));
                line = buf;
            } else {
                line = "YOU HAVE THE FLAG  \xC2\xB7  STAND IN YOUR BASE CIRCLE FOR 7s";
            }
            lc = kGreen;
        } else if (own.carrier >= 0) {
            if (own.captureProgress > 0.0f) {
                std::snprintf(buf, sizeof(buf), "ENEMY CAPTURING YOUR FLAG  \xC2\xB7  %ds",
                              static_cast<int>(std::ceil(std::max(0.0f, VersusConfig::kCaptureHoldTime - own.captureProgress))));
                line = buf;
            } else {
                line = "YOUR FLAG IS TAKEN  \xC2\xB7  STOP THE CARRIER";
            }
            lc = kRed;
        } else if (own.dropped) {
            std::snprintf(buf, sizeof(buf), "YOUR FLAG IS DOWN  \xC2\xB7  TOUCH IT TO RETURN IT  \xC2\xB7  %d", static_cast<int>(std::ceil(own.returnIn)));
            line = buf;
            lc = kAmber;
        } else if (mate) {
            if (enemy.captureProgress > 0.0f) {
                std::snprintf(buf, sizeof(buf), "%s CAPTURING FLAG  \xC2\xB7  %ds", mate->name.c_str(),
                              static_cast<int>(std::ceil(std::max(0.0f, VersusConfig::kCaptureHoldTime - enemy.captureProgress))));
            } else {
                std::snprintf(buf, sizeof(buf), "%s HAS THE ENEMY FLAG  \xC2\xB7  COVER THEM", mate->name.c_str());
            }
            line = buf;
            lc = kGreen;
        } else {
            std::snprintf(buf, sizeof(buf), "TAKE THE ENEMY FLAG & HOLD YOUR BASE CIRCLE FOR 7s  \xC2\xB7  FIRST TO %d", VersusConfig::kCapturesToWin);
            line = buf;
        }
    } else if (V.objective == Objective::Bomb) {
        const bool planted = s.bomb.state == BombState::Planted;
        if (planted) line = mine == Team::T ? "BOMB PLANTED  \xC2\xB7  DEFEND IT" : "BOMB PLANTED  \xC2\xB7  DEFUSE IT";
        else line = mine == Team::T ? "PLANT THE BOMB AT SITE A OR B" : "DEFEND SITES A AND B";
        std::snprintf(buf, sizeof(buf), "  \xC2\xB7  FIRST TO %d ROUNDS", VersusConfig::kBombRoundsToWin);
        line += buf;
        if (planted) lc = kAmber;
    } else if (V.objective == Objective::Domination) {
        std::snprintf(buf, sizeof(buf), "DOMINATION  \xC2\xB7  HOLD A / B / C  \xC2\xB7  FIRST TO %d", VersusConfig::kDomPointsToWin);
        line = buf;
        lc = kCyan;
    } else if (V.objective == Objective::GunGame) {
        const int myTier = me ? std::clamp(me->gunGameTier, 0, VersusConfig::kGunGameTiers - 1) : 0;
        const WeaponId curW = kGunGameLadder[myTier];
        if (myTier + 1 < VersusConfig::kGunGameTiers) {
            const WeaponId nxtW = kGunGameLadder[myTier + 1];
            std::snprintf(buf, sizeof(buf), "GUN GAME  \xC2\xB7  TIER %d/%d: %s  \xE2\x86\x92  NEXT: %s",
                          myTier + 1, VersusConfig::kGunGameTiers, getWeaponSpec(curW).name, getWeaponSpec(nxtW).name);
        } else {
            std::snprintf(buf, sizeof(buf), "GUN GAME FINALE  \xC2\xB7  TIER 14/14: %s KILL TO WIN!", getWeaponSpec(curW).name);
        }
        line = buf;
        lc = kAmber;
    } else {
        std::snprintf(buf, sizeof(buf), "FIRST TEAM TO %d  \xC2\xB7  A KILL SCORES %d", VersusConfig::kPointsToWin, V.killPoints);
        line = buf;
    }
    if (me && V.objective != Objective::Domination && V.objective != Objective::GunGame) {
        std::snprintf(buf, sizeof(buf), "  \xC2\xB7  %d RESPAWN%s LEFT", me->respawnsLeft, me->respawnsLeft == 1 ? "" : "S");
        line += buf;
    }
    const float lw = textWidth(line, tfSmall_) + sc(32), lh = sc(24), ly = y + th + sc(6);
    glass(cx - lw * 0.5f, ly, lw, lh, lh * 0.5f, 0.66f);
    text(line, cx - lw * 0.5f, ly, lw, lh, tfSmall_, lc, DWRITE_TEXT_ALIGNMENT_CENTER);
    float extraH = 0.0f;
    // Domination: live A / B / C capture badge strip right below the mode pill!
    if (V.objective == Objective::Domination) {
        const float bw = sc(76), bh = sc(24), bgap = sc(8);
        const float bx0 = cx - (bw * 3.0f + bgap * 2.0f) * 0.5f;
        const float by0 = ly + lh + sc(5);
        for (int zi = 0; zi < 3; ++zi) {
            const DomZone& z = V.domZones[zi];
            const float bx = bx0 + zi * (bw + bgap);
            const D2D1_COLOR_F zc = z.contested ? kRed : (z.owner == 0 ? teamColor(Team::T) : (z.owner == 1 ? teamColor(Team::CT) : rgba(0.75f, 0.78f, 0.84f)));
            glass(bx, by0, bw, bh, sc(6), 0.76f);
            const float prog = std::fabs(z.progress);
            const D2D1_COLOR_F fc = z.progress >= 0.0f ? teamColor(Team::T) : teamColor(Team::CT);
            if (prog > 0.02f) fillRound(bx + sc(2), by0 + bh - sc(4.5f), (bw - sc(4)) * prog, sc(3), sc(1.5f), fc);
            strokeRound(bx + 0.5f, by0 + 0.5f, bw - 1, bh - 1, sc(6), rgba(zc.r, zc.g, zc.b, 0.85f), sc(1.3f));
            char zb[20];
            std::snprintf(zb, sizeof(zb), z.contested ? "%c !" : "%c  %d%%", z.label, static_cast<int>(std::lround(prog * 100.0f)));
            textS(zb, bx, by0, bw, bh - sc(2), tfSmall_, z.contested ? kRed : kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        extraH = bh + sc(6);
    }
    if (s.enemyHoldFire) {
        const std::string hold = "TEST PLAY  \xC2\xB7  ENEMIES HOLD FIRE";
        const float hw = textWidth(hold, tfSmall_) + sc(32), hy = ly + lh + sc(6) + extraH;
        glass(cx - hw * 0.5f, hy, hw, lh, lh * 0.5f, 0.66f);
        text(hold, cx - hw * 0.5f, hy, hw, lh, tfSmall_, kAmber, DWRITE_TEXT_ALIGNMENT_CENTER);
        extraH += lh + sc(6);
    }
    {
        const std::string lbKey = activeBinds_ ? keyName(activeBinds_->key(BindAction::Scoreboard)) : "TAB";
        const std::string lbHint = humanPlayer(s)
            ? (lbKey + ": LEADERBOARD  \xC2\xB7  HOLD ALT: TACTICAL WHEEL")
            : ("AI SPECTATOR MODE  \xC2\xB7  " + lbKey + ": LEADERBOARD");
        const float hintY = ly + lh + sc(3) + extraH;
        textS(lbHint, cx - sc(160), hintY, sc(320), sc(18), tfSmall_, rgba(0.74f, 0.78f, 0.84f, 0.78f), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void Renderer::drawVersusMarkers(const GameState& s, const Player* local) {
    if (s.phase == Phase::MatchOver) return;
    const Vec3 from = local ? local->pos : camPos_;
    auto marker = [&](const Vec3& p, D2D1_COLOR_F c, const char* label) {
        float sx, sy;
        if (!worldToScreen(p, sx, sy) || sx < 0 || sy < 0 || sx > width_ || sy > height_) return;
        sy = std::max(sy, sc(116));
        const float r = sc(7);
        fillCircle(sx, sy, r + sc(2), rgba(0, 0, 0, 0.6f));
        fillCircle(sx, sy, r, c);
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%s  %d m", label, static_cast<int>(std::lround(length(p - from))));
        textS(buf, sx - sc(90), sy + r + sc(2), sc(180), sc(20), tfSmall_, rgba(1, 1, 1, 0.85f), DWRITE_TEXT_ALIGNMENT_CENTER);
    };
    const Team mine = local ? local->team : Team::T;
    if (s.versus.objective == Objective::Flag) {
        const TeamFlag& own = s.versus.flags[sideIndex(mine)];
        const TeamFlag& enemy = s.versus.flags[1 - sideIndex(mine)];
        const D2D1_COLOR_F ownC = teamColor(mine), enemyC = teamColor(mine == Team::T ? Team::CT : Team::T);
        const bool carrying = local && enemy.carrier == local->id;
        if (!carrying) marker(enemy.pos + Vec3{0.0f, 2.5f, 0.0f}, enemyC, enemy.carrier >= 0 ? "TEAM CARRIER" : "ENEMY FLAG");
        if (own.carrier >= 0 || own.dropped) marker(own.pos + Vec3{0.0f, 2.5f, 0.0f}, ownC, own.carrier >= 0 ? "YOUR FLAG, TAKEN" : "YOUR FLAG");
        if (carrying || (own.carrier < 0 && !own.dropped)) marker(own.home + Vec3{0.0f, 2.3f, 0.0f}, ownC, "YOUR BASE");
    } else if (s.versus.objective == Objective::Bomb) {
        const GameMap& map = getGameMap();
        if (s.bomb.state == BombState::Planted) {
            marker(s.bomb.pos + Vec3{0.0f, 0.9f, 0.0f}, kRed, "BOMB");
        } else {
            if (mine == Team::T && s.bomb.state == BombState::Dropped) marker(s.bomb.pos + Vec3{0.0f, 0.9f, 0.0f}, kAmber, "BOMB");
            for (const BombSite& site : map.sites) {
                const char label[8] = {'S', 'I', 'T', 'E', ' ', site.label, 0};
                marker(Vec3{site.x, site.y + 2.0f, site.z}, rgba(0.95f, 0.45f, 0.25f, 0.9f), label);
            }
        }
    } else if (s.versus.objective == Objective::Domination) {
        for (int zi = 0; zi < 3; ++zi) {
            const DomZone& z = s.versus.domZones[zi];
            const D2D1_COLOR_F c = z.contested ? kRed : (z.owner == 0 ? teamColor(Team::T) : (z.owner == 1 ? teamColor(Team::CT) : rgba(0.88f, 0.90f, 0.94f)));
            char lbl[16];
            std::snprintf(lbl, sizeof(lbl), "FLAG %c", z.label);
            marker(z.pos + Vec3{0.0f, 2.7f, 0.0f}, c, lbl);
            // If local player is standing inside this capture ring, draw a prominent center capture progress bar!
            if (local && local->alive && distXZ(local->pos, z.pos) <= z.radius && std::fabs(local->pos.y - z.pos.y) <= 2.4f) {
                const float W = float(width_), H = float(height_);
                const float bw = sc(280), bh = sc(38);
                const float bx = W * 0.5f - bw * 0.5f, by = H * 0.72f;
                glass(bx, by, bw, bh, sc(8), 0.82f);
                const float prog = std::fabs(z.progress);
                const D2D1_COLOR_F fc = z.contested ? kRed : (z.progress >= 0.0f ? teamColor(Team::T) : teamColor(Team::CT));
                fillRound(bx + sc(12), by + bh - sc(10), (bw - sc(24)) * prog, sc(5), sc(2.5f), fc);
                char capTxt[64];
                if (z.contested) std::snprintf(capTxt, sizeof(capTxt), "OBJECTIVE %c  \xC2\xB7  CONTESTED", z.label);
                else if (z.owner == sideIndex(local->team)) std::snprintf(capTxt, sizeof(capTxt), "OBJECTIVE %c  \xC2\xB7  SECURED", z.label);
                else std::snprintf(capTxt, sizeof(capTxt), "CAPTURING %c  \xC2\xB7  %d%%", z.label, static_cast<int>(std::lround(prog * 100.0f)));
                textS(capTxt, bx, by + sc(4), bw, sc(22), tfSmall_, z.contested ? kRed : kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }
}

void Renderer::drawCompass(const GameState& s, const Player& viewer, float camYaw) {
    const float W = float(width_);
    const float cx = W * 0.5f;
    const float rw = sc(460), rh = sc(24), rx = cx - rw * 0.5f, ry = sc(4);
    const float halfFovDeg = 58.0f;
    const float pxPerDeg = (rw * 0.5f) / halfFovDeg;
    const float heading = yawToBearingDeg(camYaw);

    // Translucent dark tactical ribbon with crisp edge border and gold hairline.
    fillRound(rx, ry, rw, rh, sc(7), rgba(0.014f, 0.018f, 0.024f, 0.72f));
    strokeRound(rx + 0.5f, ry + 0.5f, rw - 1.0f, rh - 1.0f, sc(7), rgba(1.0f, 1.0f, 1.0f, 0.11f));

    d2dRt_->PushAxisAlignedClip(D2D1::RectF(rx + sc(4), ry, rx + rw - sc(4), ry + rh), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const int baseDeg = static_cast<int>(std::floor((heading - halfFovDeg) / 5.0f)) * 5;
    for (int d = baseDeg - 5; d <= baseDeg + 130; d += 5) {
        const int norm = ((d % 360) + 360) % 360;
        const float delta = bearingDeltaDeg(static_cast<float>(norm), heading);
        if (std::fabs(delta) > halfFovDeg + 4.0f) continue;
        const float tx = cx + delta * pxPerDeg;
        const float edgeFade = clampf(1.0f - (std::fabs(delta) / halfFovDeg) * (std::fabs(delta) / halfFovDeg) * 0.82f, 0.12f, 1.0f);
        const char* card = cardinalLabel(norm);
        const bool major = (norm % 15 == 0);
        const float tickH = card ? sc(6.5f) : (major ? sc(5.0f) : sc(3.0f));
        const D2D1_COLOR_F tickCol = (norm == 0) ? rgba(0.98f, 0.68f, 0.18f, 0.95f * edgeFade)
                                                 : rgba(0.84f, 0.88f, 0.94f, (major ? 0.72f : 0.34f) * edgeFade);
        line(tx, ry + sc(2), tx, ry + sc(2) + tickH, tickCol, card ? sc(1.7f) : sc(1.1f));
        if (card) {
            const bool primary = (norm % 90 == 0);
            const D2D1_COLOR_F cCol = (norm == 0) ? rgba(1.0f, 0.76f, 0.24f, 0.98f * edgeFade)
                                      : primary   ? rgba(1.0f, 1.0f, 1.0f, 0.95f * edgeFade)
                                                  : rgba(0.74f, 0.80f, 0.88f, 0.86f * edgeFade);
            textS(card, tx - sc(18), ry + sc(8), sc(36), sc(16), tfSmall_, cCol, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (norm % 30 == 0) {
            char nb[8];
            std::snprintf(nb, sizeof(nb), "%03d", norm);
            textS(nb, tx - sc(18), ry + sc(8), sc(36), sc(16), tfTiny_ ? tfTiny_ : tfSmall_,
                  rgba(0.68f, 0.74f, 0.80f, 0.72f * edgeFade), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    auto plotWorldMarker = [&](const Vec3& wp, D2D1_COLOR_F col, float r, bool diamond) {
        Vec3 to = wp - viewer.pos;
        if (to.x * to.x + to.z * to.z < 0.25f) return;
        const float bDeg = yawToBearingDeg(std::atan2(to.x, to.z));
        const float delta = bearingDeltaDeg(bDeg, heading);
        const bool clamped = std::fabs(delta) > halfFovDeg - 4.0f;
        const float cDelta = clampf(delta, -(halfFovDeg - 4.0f), halfFovDeg - 4.0f);
        const float mx = cx + cDelta * pxPerDeg;
        const float my = ry + rh * 0.56f;
        D2D1_COLOR_F mc = col;
        if (clamped) mc.a *= 0.55f;
        if (diamond) {
            line(mx, my - r, mx + r, my, mc, sc(2.0f));
            line(mx + r, my, mx, my + r, mc, sc(2.0f));
            line(mx, my + r, mx - r, my, mc, sc(2.0f));
            line(mx - r, my, mx, my - r, mc, sc(2.0f));
            fillCircle(mx, my, r * 0.48f, mc);
        } else {
            fillCircle(mx, my, r, rgba(0.0f, 0.0f, 0.0f, 0.65f * mc.a));
            fillCircle(mx, my, r * 0.72f, mc);
        }
    };

    // Unsuppressed enemy gunfire bearing blips (pulsing crimson diamonds).
    for (const CompassBlip& b : compassBlips_) {
        const float a = clampf(b.ttl / std::max(0.1f, b.maxTtl), 0.0f, 1.0f);
        const float pulse = 1.0f + 0.25f * std::sin((b.maxTtl - b.ttl) * 14.0f);
        plotWorldMarker(b.pos, rgba(1.0f, 0.22f, 0.16f, 0.96f * a), sc(4.4f) * pulse, true);
    }
    // Team tactical pings projected onto the compass.
    for (const TacticalPing& pg : s.pings) {
        if (pg.team != viewer.team || pg.ttl <= 0.0f) continue;
        const float a = clampf(pg.ttl / 1.0f, 0.0f, 1.0f);
        D2D1_COLOR_F pc = pg.kind == PingKind::Enemy  ? rgba(1.0f, 0.26f, 0.20f, 0.95f * a)
                        : pg.kind == PingKind::Defend ? rgba(0.98f, 0.68f, 0.16f, 0.95f * a)
                                                      : rgba(0.28f, 0.86f, 1.0f, 0.95f * a);
        plotWorldMarker(pg.pos, pc, sc(4.2f), true);
    }
    // Active Recon UAV reveals all living enemies directly on the magnetic bearing compass!
    if (s.uavTimer[viewer.team == Team::T ? 0 : 1] > 0.0f) {
        const float pulse = 0.72f + 0.28f * std::sin(frameTime_ * 8.0f);
        for (const Player& ep : s.players) {
            if (!ep.alive || ep.team == viewer.team) continue;
            plotWorldMarker(ep.pos, rgba(1.0f, 0.24f, 0.20f, 0.92f * pulse), sc(4.2f), true);
        }
    }
    // Planted C4 / Versus Flag objective bearings.
    if (s.bomb.state == BombState::Planted && s.phase == Phase::Live) {
        const float pulse = 0.65f + 0.35f * std::sin(s.time * 9.0f);
        plotWorldMarker(s.bomb.pos, rgba(1.0f, 0.18f, 0.14f, pulse), sc(5.0f), false);
    }
    if (s.mode == GameMode::Versus && s.versus.objective == Objective::Flag) {
        const Team enemyTeam = viewer.team == Team::T ? Team::CT : Team::T;
        const TeamFlag& ef = s.versus.flags[sideIndex(enemyTeam)];
        if (ef.carrier != viewer.id) plotWorldMarker(ef.pos, teamColor(enemyTeam), sc(4.6f), false);
    } else if (s.mode == GameMode::Versus && s.versus.objective == Objective::Domination) {
        for (int zi = 0; zi < 3; ++zi) {
            const DomZone& z = s.versus.domZones[zi];
            const D2D1_COLOR_F zc = z.contested ? kRed : (z.owner == 0 ? teamColor(Team::T) : (z.owner == 1 ? teamColor(Team::CT) : rgba(0.86f, 0.88f, 0.92f)));
            plotWorldMarker(z.pos, zc, sc(4.6f), false);
        }
    }
    d2dRt_->PopAxisAlignedClip();

    // Center golden caret + crisp numeric bearing readout tucked cleanly below the ribbon (zero overlap with 'N').
    line(cx - sc(4.5f), ry - sc(1.0f), cx, ry + sc(4.0f), kAmber, sc(2.0f));
    line(cx + sc(4.5f), ry - sc(1.0f), cx, ry + sc(4.0f), kAmber, sc(2.0f));
    char hBuf[16];
    const int degI = static_cast<int>(std::lround(heading)) % 360;
    std::snprintf(hBuf, sizeof(hBuf), "%03d\xC2\xB0", degI);
    const float pillW = sc(42), pillH = sc(13);
    const float pillY = ry + rh + sc(1);
    fillRound(cx - pillW * 0.5f, pillY, pillW, pillH, sc(4), rgba(0.02f, 0.025f, 0.032f, 0.92f));
    strokeRound(cx - pillW * 0.5f + 0.5f, pillY + 0.5f, pillW - 1.0f, pillH - 1.0f, sc(4), rgba(0.98f, 0.68f, 0.18f, 0.72f));
    text(hBuf, cx - pillW * 0.5f, pillY, pillW, pillH, tfTiny_ ? tfTiny_ : tfSmall_, kAmber, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Renderer::drawRadialWheel(const GameState& s, const Player& local, int sector, float rx, float ry) {
    (void)s;
    const float W = float(width_), H = float(height_);
    const float cx = W * 0.5f, cy = H * 0.5f;
    const float outerR = sc(172), innerR = sc(58);

    auto countNade = [&](WeaponId nid) {
        int c = 0;
        for (WeaponId g : local.grenades)
            if (g == nid) ++c;
        return c;
    };
    const int nHe = countNade(WeaponId::HeGrenade);
    const int nSm = countNade(WeaponId::SmokeGrenade);
    const int nFl = countNade(WeaponId::Flashbang);
    const bool nightMode = (lightingMood_ == 3);

    struct WedgeMeta {
        const char* title;
        std::string sub;
        bool avail;
        bool active;
    };
    const WedgeMeta wedges[8] = {
        {"HE GRENADE",  nHe > 0 ? ("x" + std::to_string(nHe)) : "EMPTY", nHe > 0, local.activeWeapon() == WeaponId::HeGrenade},
        {"SMOKE",       nSm > 0 ? ("x" + std::to_string(nSm)) : "EMPTY", nSm > 0, local.activeWeapon() == WeaponId::SmokeGrenade},
        {"FLASHBANG",   nFl > 0 ? ("x" + std::to_string(nFl)) : "EMPTY", nFl > 0, local.activeWeapon() == WeaponId::Flashbang},
        {"ROAD FLARE",  local.flares > 0 ? ("x" + std::to_string(local.flares) + " [H]") : "EMPTY", local.flares > 0, false},
        {"SUPPRESSOR",  local.isSuppressed() ? "ON [K]" : "OFF [K]", true, local.isSuppressed()},
        {"OPTIC DOT",   "CYCLE [U]", true, false},
        {"FLASHLIGHT",  flashlightOn_ ? "ON [T]" : "OFF [T]", true, flashlightOn_},
        {nightMode ? "NIGHT VISION" : "LASER SIGHT",
         nightMode ? (nvgOn_ ? "ON [N]" : "OFF [N]") : (laserOn_ ? "ON [L]" : "OFF [L]"),
         true, nightMode ? nvgOn_ : laserOn_},
    };

    // Soft dark frosted ring backdrop.
    fillCircle(cx, cy, outerR + sc(4), rgba(0.012f, 0.016f, 0.022f, 0.62f));
    brush_->SetColor(rgba(1.0f, 1.0f, 1.0f, 0.14f));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outerR + sc(4), outerR + sc(4)), brush_, sc(1.4f));

    // Draw each of the 8 annular wedges using Direct2D PathGeometry.
    if (d2dFactory_) {
        for (int i = 0; i < 8; ++i) {
            const bool hov = (i == sector);
            const float a0 = (static_cast<float>(i) * 45.0f - 22.5f - 90.0f) * (kPi / 180.0f);
            const float a1 = (static_cast<float>(i) * 45.0f + 22.5f - 90.0f) * (kPi / 180.0f);
            const float rOut = hov ? (outerR + sc(8)) : outerR;
            const float rIn = innerR + sc(2);
            ID2D1PathGeometry* path = nullptr;
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&path)) && path) {
                ID2D1GeometrySink* sink = nullptr;
                if (SUCCEEDED(path->Open(&sink)) && sink) {
                    D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * rIn, cy + std::sin(a0) * rIn);
                    D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a0) * rOut, cy + std::sin(a0) * rOut);
                    D2D1_POINT_2F p2 = D2D1::Point2F(cx + std::cos(a1) * rOut, cy + std::sin(a1) * rOut);
                    D2D1_POINT_2F p3 = D2D1::Point2F(cx + std::cos(a1) * rIn, cy + std::sin(a1) * rIn);
                    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(p1);
                    sink->AddArc(D2D1::ArcSegment(p2, D2D1::SizeF(rOut, rOut), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    sink->AddLine(p3);
                    sink->AddArc(D2D1::ArcSegment(p0, D2D1::SizeF(rIn, rIn), 0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    sink->Release();
                }
                D2D1_COLOR_F fillCol = hov ? (wedges[i].avail ? rgba(0.98f, 0.64f, 0.16f, 0.34f) : rgba(0.85f, 0.24f, 0.20f, 0.25f))
                                           : (wedges[i].active ? rgba(0.24f, 0.68f, 0.88f, 0.18f) : rgba(0.03f, 0.04f, 0.055f, 0.56f));
                D2D1_COLOR_F edgeCol = hov ? kAmber : rgba(1.0f, 1.0f, 1.0f, 0.10f);
                brush_->SetColor(fillCol);
                d2dRt_->FillGeometry(path, brush_);
                brush_->SetColor(edgeCol);
                d2dRt_->DrawGeometry(path, brush_, hov ? sc(2.2f) : sc(1.0f));
                path->Release();
            }
        }
    }

    // Wedge labels positioned cleanly along each sector midpoint radius.
    const float labelR = (innerR + outerR) * 0.52f;
    for (int i = 0; i < 8; ++i) {
        const float midA = (static_cast<float>(i) * 45.0f - 90.0f) * (kPi / 180.0f);
        const float lx = cx + std::cos(midA) * labelR;
        const float ly = cy + std::sin(midA) * labelR;
        const bool hov = (i == sector);
        const D2D1_COLOR_F tCol = !wedges[i].avail ? rgba(0.50f, 0.52f, 0.56f, 0.72f)
                                : hov              ? kWhite
                                                   : rgba(0.90f, 0.93f, 0.96f, 0.92f);
        const D2D1_COLOR_F sCol = !wedges[i].avail ? rgba(0.65f, 0.32f, 0.30f, 0.80f)
                                : hov              ? kAmber
                                : wedges[i].active ? kCyan
                                                   : kDim;
        textS(wedges[i].title, lx - sc(54), ly - sc(16), sc(108), sc(18), tfSmall_, tCol, DWRITE_TEXT_ALIGNMENT_CENTER);
        textS(wedges[i].sub, lx - sc(48), ly + sc(1), sc(96), sc(16), tfTiny_ ? tfTiny_ : tfSmall_, sCol, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Center dark glass hub + directional cursor pip.
    fillCircle(cx, cy, innerR, rgba(0.016f, 0.020f, 0.028f, 0.92f));
    brush_->SetColor(sector >= 0 ? kAmber : rgba(1.0f, 1.0f, 1.0f, 0.25f));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), innerR, innerR), brush_, sc(1.8f));
    if (sector >= 0 && sector < 8) {
        textS(wedges[sector].title, cx - innerR + sc(6), cy - sc(18), (innerR - sc(6)) * 2.0f, sc(20), tfSmall_, kAmber,
              DWRITE_TEXT_ALIGNMENT_CENTER);
        textS("RELEASE ALT", cx - innerR + sc(6), cy + sc(2), (innerR - sc(6)) * 2.0f, sc(16), tfTiny_ ? tfTiny_ : tfSmall_, kDim,
              DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        textS("TACTICAL", cx - innerR + sc(6), cy - sc(18), (innerR - sc(6)) * 2.0f, sc(20), tfSmall_, kWhite,
              DWRITE_TEXT_ALIGNMENT_CENTER);
        textS("FLICK TO USE", cx - innerR + sc(6), cy + sc(2), (innerR - sc(6)) * 2.0f, sc(16), tfTiny_ ? tfTiny_ : tfSmall_, kDim,
              DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    // Live virtual selector pip showing where the mouse flick points!
    const float px = cx + clampf(rx, -outerR, outerR);
    const float py = cy + clampf(ry, -outerR, outerR);
    if (rx * rx + ry * ry > 16.0f) {
        line(cx, cy, px, py, rgba(0.98f, 0.68f, 0.18f, 0.45f), sc(1.8f));
    }
    fillCircle(px, py, sc(5.0f), kAmber);
    fillCircle(px, py, sc(2.2f), kWhite);
}

void Renderer::drawMatchPodiumHud(const GameState& s, POINT mouse, bool scoreboardOpen,
                                  const CareerProfile* profile, const MatchXpSummary* matchXp) {
    const float W = float(width_), H = float(height_);
    const Player* local = humanPlayer(s);
    const bool won = local && local->team == s.matchWinner && !s.matchDraw;
    const D2D1_COLOR_F wc = s.matchDraw ? kAmber : (won ? kGreen : kRed);

    // Subtle cinematic top/bottom edge gradients to make text pop over the 3D podium without obscuring operators.
    fillGradient(0, 0, W, sc(148), rgba(0.008f, 0.010f, 0.016f, 0.78f), rgba(0.008f, 0.010f, 0.016f, 0.0f), true);
    fillGradient(0, H - sc(180), W, sc(180), rgba(0.008f, 0.010f, 0.016f, 0.0f), rgba(0.008f, 0.010f, 0.016f, 0.86f), true);

    // Compact top victory/defeat headline banner (leaves the entire center stage open for the 3D squad!).
    const float pw = sc(560), ph = sc(102);
    const float px = W * 0.5f - pw * 0.5f, py = sc(14);
    glass(px, py, pw, ph, sc(14), 0.84f);
    fillRound(px + pw * 0.5f - sc(48), py + sc(10), sc(96), sc(4), sc(2), wc);
    textS(s.matchDraw ? "MATCH DRAW" : (won ? "VICTORY" : "DEFEAT"), px, py + sc(14), pw, sc(52), tfHuge_, wc,
          DWRITE_TEXT_ALIGNMENT_CENTER);
    char buf[128];
    if (s.mode == GameMode::Versus) {
        const RoundEndReason why = s.roundHistory.empty() ? RoundEndReason::None : s.roundHistory.back().reason;
        const char* unit = s.versus.objective == Objective::Flag ? "captures"
                         : s.versus.objective == Objective::Bomb ? "rounds"
                         : s.versus.objective == Objective::GunGame ? "tiers"
                                                                    : "points";
        const char* how = why == RoundEndReason::TimeExpired ? "Time ran out  \xC2\xB7  " : "";
        if (s.matchDraw) std::snprintf(buf, sizeof(buf), "%sLevel at %d %s each  \xC2\xB7  %s", how, s.scoreT, unit, getGameMap().name.c_str());
        else {
            const bool tWon = s.matchWinner == Team::T;
            std::snprintf(buf, sizeof(buf), "%s%s wins %d - %d %s  \xC2\xB7  %s", how, teamName(s.matchWinner),
                          tWon ? s.scoreT : s.scoreCT, tWon ? s.scoreCT : s.scoreT, unit, getGameMap().name.c_str());
        }
    } else {
        std::snprintf(buf, sizeof(buf), "%s wins %d - %d  \xC2\xB7  %s", teamName(s.matchWinner),
                      std::max(s.scoreT, s.scoreCT), std::min(s.scoreT, s.scoreCT), getGameMap().name.c_str());
    }
    text(buf, px, py + sc(66), pw, sc(28), tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Top-left Career Rank & Match XP Progression Card + Top-right Match Medals Summary (never obscures 3D squad!)
    if (profile && !scoreboardOpen) {
        const float cx = sc(20), cy = sc(14), cw = sc(330), ch = sc(110);
        glass(cx, cy, cw, ch, sc(12), 0.84f);
        strokeRound(cx + 0.5f, cy + 0.5f, cw - 1, ch - 1, sc(12), rgba(0.98f, 0.72f, 0.22f, 0.36f));
        const int rIdx = profile->rankIndex();
        char rbuf[96];
        std::snprintf(rbuf, sizeof(rbuf), "RANK %d  \xC2\xB7  %s", rIdx + 1, profile->rankName());
        textS(rbuf, cx + sc(14), cy + sc(10), cw - sc(28), sc(24), tfMed_, rgba(1.0f, 0.80f, 0.26f));
        const int earnedXp = matchXp ? matchXp->matchXp : 0;
        const bool promoted = matchXp && matchXp->newRank > matchXp->prevRank;
        std::snprintf(rbuf, sizeof(rbuf), "%s+%d XP", promoted ? "RANK UP!  " : "", earnedXp);
        text(rbuf, cx + sc(14), cy + sc(36), cw - sc(28), sc(18), tfSmall_, promoted ? kGreen : rgba(0.45f, 0.96f, 0.60f));
        std::snprintf(rbuf, sizeof(rbuf), "%d XP TO NEXT", profile->xpToNextRank());
        text(rbuf, cx + sc(14), cy + sc(36), cw - sc(28), sc(18), tfTiny_, kDim, DWRITE_TEXT_ALIGNMENT_TRAILING);
        // Smooth XP progress bar
        const float bx = cx + sc(14), by = cy + sc(60), bw = cw - sc(28), bh = sc(8);
        fillRound(bx, by, bw, bh, sc(4), rgba(1, 1, 1, 0.14f));
        fillRound(bx, by, std::max(sc(6), bw * profile->rankProgress()), bh, sc(4), rgba(0.98f, 0.72f, 0.20f));
        std::snprintf(rbuf, sizeof(rbuf), "CAREER K/D %.2f  \xC2\xB7  WINS %d  \xC2\xB7  BEST %.0fm",
                      profile->kdRatio(), profile->wins, profile->longestKillM);
        text(rbuf, cx + sc(14), cy + sc(78), cw - sc(28), sc(18), tfTiny_, kDim);

        // Top-right Tactical Medals Earned card
        if (matchXp) {
            int totalMedals = 0;
            for (int i = 0; i < kMedalCount; ++i) totalMedals += matchXp->medalCounts[i];
            const float mx = W - cw - sc(20);
            glass(mx, cy, cw, ch, sc(12), 0.84f);
            strokeRound(mx + 0.5f, cy + 0.5f, cw - 1, ch - 1, sc(12), rgba(0.32f, 0.86f, 1.0f, 0.32f));
            std::snprintf(rbuf, sizeof(rbuf), "TACTICAL MEDALS  (%d)", totalMedals);
            textS(rbuf, mx + sc(14), cy + sc(10), cw - sc(28), sc(22), tfSmall_, kCyan);
            float my = cy + sc(36);
            int shown = 0;
            for (int i = 0; i < kMedalCount && shown < 3; ++i) {
                if (matchXp->medalCounts[i] <= 0) continue;
                const MedalInfo& mi = medalInfo(static_cast<MedalKind>(i));
                std::snprintf(rbuf, sizeof(rbuf), "%s  x%d", mi.name, matchXp->medalCounts[i]);
                text(rbuf, mx + sc(14), my, cw - sc(92), sc(20), tfSmall_, kWhite);
                std::snprintf(rbuf, sizeof(rbuf), "+%d XP", mi.xp * matchXp->medalCounts[i]);
                text(rbuf, mx + cw - sc(86), my, sc(72), sc(20), tfSmall_, kAmber, DWRITE_TEXT_ALIGNMENT_TRAILING);
                my += sc(22);
                ++shown;
            }
            if (shown == 0) {
                text("Earn First Blood, Headhunter, Longshot & Multi-Kills", mx + sc(14), cy + sc(48), cw - sc(28), sc(36), tfTiny_, kDim);
            }
        }
    }

    // Floating MVP Award Plaques positioned directly under each 3D podium operator!
    const D2D1_COLOR_F rankCols[3] = {
        rgba(0.98f, 0.76f, 0.22f), // #1 Gold
        rgba(0.78f, 0.84f, 0.94f), // #2 Silver
        rgba(0.86f, 0.58f, 0.36f), // #3 Bronze
    };
    if (!scoreboardOpen) {
        for (int k = 0; k < 3; ++k) {
            const PodiumTag& pt = podiumTags_[k];
            if (!pt.ok) continue;
            const Player* p = findPlayer(s, pt.playerId);
            if (!p) continue;
            const float cw = (k == 0) ? sc(236) : sc(206);
            const float ch = (k == 0) ? sc(96) : sc(86);
            const float cx0 = clampf(pt.x - cw * 0.5f, sc(16), W - cw - sc(16));
            const float cy0 = clampf(pt.y + sc(6), H * 0.58f, H - ch - sc(92));
            glass(cx0, cy0, cw, ch, sc(10), 0.86f);
            fillRound(cx0 + sc(10), cy0, cw - sc(20), sc(3.5f), sc(1.75f), rankCols[k]);
            char badge[64];
            std::snprintf(badge, sizeof(badge), "#%d  %s", k + 1, pt.award);
            textS(badge, cx0 + sc(10), cy0 + sc(8), cw - sc(20), sc(18), tfSmall_, rankCols[k], DWRITE_TEXT_ALIGNMENT_CENTER);
            textS(p->name, cx0 + sc(10), cy0 + sc(26), cw - sc(20), sc(26), k == 0 ? tfMed_ : tfBody_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
            char stBuf[64];
            std::snprintf(stBuf, sizeof(stBuf), "%d K  \xC2\xB7  %d A  \xC2\xB7  %d D  \xC2\xB7  %d PTS", p->kills, p->assists, p->deaths, p->score);
            text(stBuf, cx0 + sc(8), cy0 + ch - sc(26), cw - sc(16), sc(20), tfSmall_, teamColor(p->team), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    // Bottom center action dock: PLAY AGAIN · TACTICAL REPLAY · SCOREBOARD · MAIN MENU.
    const float bw = sc(192), bh = sc(46), gap = sc(12);
    const float totalW = bw * 4.0f + gap * 3.0f;
    const float bx = W * 0.5f - totalW * 0.5f, by = H - bh - sc(20);
    menuButton(bx, by, bw, bh, "PLAY AGAIN", {UiAction::RestartMatch, 0}, mouse, 1, tfMed_);
    menuButton(bx + (bw + gap) * 1.0f, by, bw, bh, matchReplayOpen_ ? "HIDE REPLAY" : "TACTICAL REPLAY",
               {UiAction::ToggleMatchReplay, 0}, mouse, matchReplayOpen_ ? 2 : 0, tfSmall_);
    menuButton(bx + (bw + gap) * 2.0f, by, bw, bh, scoreboardOpen ? "HIDE STATS [TAB]" : "SCOREBOARD [TAB]",
               {UiAction::ToggleScoreboard, 0}, mouse, scoreboardOpen ? 2 : 0, tfSmall_);
    menuButton(bx + (bw + gap) * 3.0f, by, bw, bh, "MAIN MENU", {UiAction::ReturnToMenu, 0}, mouse, 0, tfMed_);

    if (scoreboardOpen) {
        drawScoreboard(s, local ? local->id : -1, true);
    } else if (matchReplayOpen_) {
        drawMatchReplayPanel(s, mouse);
    }
}

void Renderer::drawMatchReplayPanel(const GameState& s, POINT mouse) {
    const float W = float(width_), H = float(height_);
    const GameMap& map = getGameMap();
    const auto& log = s.replayLog;
    const float dur = std::max(1.0f, log.duration);
    if (matchReplayPlaying_ && !log.frames.empty()) {
        matchReplayTime_ += frameDt_ * matchReplaySpeed_;
        if (matchReplayTime_ > dur) matchReplayTime_ = 0.0f;
    }
    const float pw = std::min(W * 0.72f, sc(820));
    const float ph = std::min(H * 0.72f, sc(610));
    const float px = W * 0.5f - pw * 0.5f;
    const float py = H * 0.47f - ph * 0.5f;

    glass(px, py, pw, ph, sc(14), 0.92f);
    strokeRound(px + 0.5f, py + 0.5f, pw - 1.0f, ph - 1.0f, sc(14), rgba(0.32f, 0.86f, 1.0f, 0.42f), sc(1.4f));

    // Header
    char hdr[128];
    std::snprintf(hdr, sizeof(hdr), "TACTICAL MINIMAP REPLAY  \xC2\xB7  %zu KILLS  \xC2\xB7  %zu GRENADES",
                  log.kills.size(), log.nades.size());
    textS(hdr, px + sc(20), py + sc(15), pw - sc(168), sc(24), tfBody_, kWhite);
    char spdBuf[32];
    std::snprintf(spdBuf, sizeof(spdBuf), "%.0fX SPEED", matchReplaySpeed_);
    menuButton(px + pw - sc(136), py + sc(12), sc(116), sc(28), spdBuf, {UiAction::ReplaySpeed, 0}, mouse, 0, tfTiny_);

    // Square map viewport
    const float mapAreaH = ph - sc(138);
    const float mapAreaW = pw - sc(40);
    const float mapSide = std::min(mapAreaW, mapAreaH);
    const float mx = px + (pw - mapSide) * 0.5f;
    const float my = py + sc(50);
    const float mapSpan = std::max(1.0f, std::max(map.width, map.depth));
    const float pad = sc(10);
    const float inner = mapSide - pad * 2.0f;
    const float ox = mx + pad + (inner - inner * (map.width / mapSpan)) * 0.5f;
    const float oy = my + pad + (inner - inner * (map.depth / mapSpan)) * 0.5f;
    const float scale = inner / mapSpan;
    auto toMap = [&](float wx, float wz) -> D2D1_POINT_2F {
        return D2D1::Point2F(ox + wx * scale, oy + (map.depth - wz) * scale);
    };

    fillRound(mx, my, mapSide, mapSide, sc(10), rgba(0.028f, 0.036f, 0.048f, 0.94f));
    strokeRound(mx + 0.5f, my + 0.5f, mapSide - 1, mapSide - 1, sc(10), rgba(1, 1, 1, 0.14f));
    d2dRt_->PushAxisAlignedClip(D2D1::RectF(mx + sc(2), my + sc(2), mx + mapSide - sc(2), my + mapSide - sc(2)),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // 1) Map geometry footprint
    for (const MapBox& b : map.boxes) {
        if (b.broken || b.maxY - b.minY < 0.35f) continue;
        const D2D1_POINT_2F p0 = toMap(b.minX, b.maxZ);
        const D2D1_POINT_2F p1 = toMap(b.maxX, b.minZ);
        const float bw2 = std::max(1.0f, p1.x - p0.x);
        const float bh2 = std::max(1.0f, p1.y - p0.y);
        const bool tall = (b.maxY - b.minY) >= 2.2f;
        fillRect(p0.x, p0.y, bw2, bh2, tall ? rgba(0.24f, 0.28f, 0.34f, 0.78f) : rgba(0.18f, 0.21f, 0.26f, 0.55f));
    }
    for (const BombSite& site : map.sites) {
        const D2D1_POINT_2F sp = toMap(site.x, site.z);
        const float sr = std::max(sc(10), site.radius * scale);
        fillCircle(sp.x, sp.y, sr, rgba(0.95f, 0.45f, 0.18f, 0.16f));
        char sl[4] = {site.label, 0};
        textS(sl, sp.x - sc(12), sp.y - sc(10), sc(24), sc(20), tfSmall_, rgba(1.0f, 0.72f, 0.38f, 0.85f), DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // 2) Optional Kill-Density Heatmap layer (warm crimson/amber engagement hotspots)
    if (matchReplayHeatmap_) {
        for (const auto& km : log.kills) {
            const D2D1_POINT_2F vp = toMap(km.victimPos.x, km.victimPos.z);
            fillCircle(vp.x, vp.y, sc(24), rgba(0.96f, 0.22f, 0.12f, 0.12f));
            fillCircle(vp.x, vp.y, sc(12), rgba(1.0f, 0.52f, 0.14f, 0.20f));
        }
    }

    // 3) Grenade & Smoke rings near current timestamp
    for (const auto& nm : log.nades) {
        const float age = matchReplayTime_ - nm.time;
        if (age < 0.0f) continue;
        const float maxAge = (nm.type == WeaponId::SmokeGrenade) ? 10.0f : 2.2f;
        if (age > maxAge) continue;
        const D2D1_POINT_2F np = toMap(nm.pos.x, nm.pos.z);
        const float fade = clampf(1.0f - age / maxAge, 0.0f, 1.0f);
        if (nm.type == WeaponId::SmokeGrenade) {
            const float r = std::max(sc(8), 3.8f * scale * clampf(age / 0.8f, 0.25f, 1.0f));
            fillCircle(np.x, np.y, r, rgba(0.68f, 0.80f, 0.88f, 0.32f * fade));
            brush_->SetColor(rgba(0.75f, 0.90f, 1.0f, 0.55f * fade));
            d2dRt_->DrawEllipse(D2D1::Ellipse(np, r, r), brush_, sc(1.4f));
        } else if (nm.type == WeaponId::HeGrenade) {
            const float r = sc(6) + sc(16) * (age / maxAge);
            brush_->SetColor(rgba(1.0f, 0.52f, 0.16f, 0.85f * fade));
            d2dRt_->DrawEllipse(D2D1::Ellipse(np, r, r), brush_, sc(2.0f));
        } else if (nm.type == WeaponId::Flashbang) {
            const float r = sc(5) + sc(14) * (age / maxAge);
            brush_->SetColor(rgba(1.0f, 1.0f, 0.90f, 0.85f * fade));
            d2dRt_->DrawEllipse(D2D1::Ellipse(np, r, r), brush_, sc(1.8f));
        }
    }

    // 4) Movement trails (last 6 seconds behind each player)
    const float trailStart = std::max(0.0f, matchReplayTime_ - 6.0f);
    for (size_t fi = 1; fi < log.frames.size(); ++fi) {
        const auto& fA = log.frames[fi - 1];
        const auto& fB = log.frames[fi];
        if (fB.time < trailStart || fA.time > matchReplayTime_) continue;
        const float alpha = clampf((fB.time - trailStart) / 6.0f, 0.08f, 0.65f);
        for (const auto& pb : fB.players) {
            if (!pb.alive) continue;
            for (const auto& pa : fA.players) {
                if (pa.id != pb.id || !pa.alive) continue;
                if (std::hypot(pb.x - pa.x, pb.z - pa.z) > 10.0f) break;
                const D2D1_COLOR_F tc = teamColor(pb.team);
                brush_->SetColor(rgba(tc.r, tc.g, tc.b, alpha * 0.65f));
                d2dRt_->DrawLine(toMap(pa.x, pa.z), toMap(pb.x, pb.z), brush_, sc(1.6f));
                break;
            }
        }
    }

    // 5) Kill sightlines (bright tracer during 3.5 s window around kill) + persistent skull pips
    for (const auto& km : log.kills) {
        if (km.time > matchReplayTime_) continue;
        const D2D1_POINT_2F kp = toMap(km.killerPos.x, km.killerPos.z);
        const D2D1_POINT_2F vp = toMap(km.victimPos.x, km.victimPos.z);
        const float age = matchReplayTime_ - km.time;
        if (age < 3.5f) {
            const float f = 1.0f - age / 3.5f;
            const D2D1_COLOR_F lc = km.headshot ? rgba(1.0f, 0.85f, 0.20f, 0.92f * f) : rgba(1.0f, 0.30f, 0.22f, 0.85f * f);
            brush_->SetColor(lc);
            d2dRt_->DrawLine(kp, vp, brush_, sc(2.0f));
        }
        const float xs = sc(3.8f);
        brush_->SetColor(rgba(1.0f, 0.28f, 0.24f, age < 3.5f ? 0.95f : 0.48f));
        d2dRt_->DrawLine(D2D1::Point2F(vp.x - xs, vp.y - xs), D2D1::Point2F(vp.x + xs, vp.y + xs), brush_, sc(1.6f));
        d2dRt_->DrawLine(D2D1::Point2F(vp.x + xs, vp.y - xs), D2D1::Point2F(vp.x - xs, vp.y + xs), brush_, sc(1.6f));
    }

    // 6) Interpolated live player markers & facing ticks at matchReplayTime_
    std::vector<GameState::MatchReplayLog::PlayerSample> curPlayers;
    if (sampleMatchReplay(log, matchReplayTime_, curPlayers)) {
        for (const auto& ps : curPlayers) {
            if (!ps.alive) continue;
            const D2D1_POINT_2F pp = toMap(ps.x, ps.z);
            const D2D1_COLOR_F tc = teamColor(ps.team);
            const float dirX = std::sin(ps.yaw), dirZ = std::cos(ps.yaw);
            brush_->SetColor(rgba(1, 1, 1, 0.85f));
            d2dRt_->DrawLine(pp, D2D1::Point2F(pp.x + dirX * sc(9), pp.y - dirZ * sc(9)), brush_, sc(1.8f));
            fillCircle(pp.x, pp.y, sc(5.5f), rgba(0, 0, 0, 0.75f));
            fillCircle(pp.x, pp.y, sc(4.2f), tc);
        }
    } else {
        text("Play a match to record tactical minimap telemetry", mx, my + mapSide * 0.46f, mapSide, sc(26), tfBody_, kDim,
             DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    d2dRt_->PopAxisAlignedClip();

    // Bottom playback dock: PLAY/PAUSE · HEATMAP · interactive scrubber bar with kill ticks · clock
    const float ctrlY = my + mapSide + sc(14);
    const float ctrlH = sc(34);
    menuButton(px + sc(20), ctrlY, sc(110), ctrlH, matchReplayPlaying_ ? "PAUSE" : "PLAY",
               {UiAction::ReplayPlayPause, 0}, mouse, matchReplayPlaying_ ? 1 : 0, tfSmall_);
    menuButton(px + sc(138), ctrlY, sc(130), ctrlH, matchReplayHeatmap_ ? "HEATMAP ON" : "HEATMAP OFF",
               {UiAction::ReplayToggleHeatmap, 0}, mouse, matchReplayHeatmap_ ? 2 : 0, tfSmall_);

    const float barX = px + sc(282);
    const float barW = pw - sc(386);
    const float barY = ctrlY + ctrlH * 0.5f - sc(6);
    const float barH = sc(12);
    replayTimelineRect_ = {barX, ctrlY, barW, ctrlH, {UiAction::ReplayScrub, 0}};
    clickTargets_.push_back(replayTimelineRect_);
    fillRound(barX, barY, barW, barH, sc(6), rgba(1, 1, 1, 0.12f));
    const float frac = clampf(matchReplayTime_ / dur, 0.0f, 1.0f);
    fillRound(barX, barY, std::max(sc(6), barW * frac), barH, sc(6), kCyan);
    // Kill event tick pips along the scrubber bar
    for (const auto& km : log.kills) {
        const float kf = clampf(km.time / dur, 0.0f, 1.0f);
        fillRect(barX + barW * kf - sc(1), barY - sc(4), sc(2.2f), barH + sc(8),
                 km.headshot ? kAmber : rgba(1.0f, 0.34f, 0.26f, 0.90f));
    }
    fillCircle(barX + barW * frac, barY + barH * 0.5f, sc(7), kWhite);

    char tbuf[32];
    const int curS = static_cast<int>(matchReplayTime_);
    const int totS = static_cast<int>(dur);
    std::snprintf(tbuf, sizeof(tbuf), "%d:%02d / %d:%02d", curS / 60, curS % 60, totS / 60, totS % 60);
    text(tbuf, barX + barW + sc(10), ctrlY, sc(84), ctrlH, tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
}

} // namespace us
