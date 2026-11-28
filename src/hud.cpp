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

        // Subtle red overhead "ENEMY" indicator (respects Settings -> Game & Audio -> Enemy labels: Off / Aim Only / Always).
        // Aim Only (default): requires aiming within a ~7 deg crosshair cone (~4 deg scoped), inside 35 m (60 m scoped),
        // with a 0.25 s acquisition delay and smooth fade so enemies still must be spotted with your own eyes.
        const int labelMode = fp.settings ? std::clamp(fp.settings->enemyLabelMode, 0, 2) : 1;
        if (labelMode > 0 && s.phase != Phase::MatchOver && !fp.buyOpen) {
            const GameMap& map = getGameMap();
            static const std::vector<PlayerHitbox> kNoPlayers;
            const Team myTeam = viewer->team;
            const bool aimOnly = (labelMode == 1);
            const bool scoped = scopeBlend_ > 0.4f;
            const float maxVisDist = aimOnly ? (scoped ? 60.0f : 35.0f) : (scoped ? 110.0f : 72.0f);
            const float coneCos = std::cos((scoped ? 4.0f : 7.0f) * kPi / 180.0f);
            const Vec3 camFwd = normalize(Vec3{camWorld_.m[2][0], camWorld_.m[2][1], camWorld_.m[2][2]});
            const float ldt = clampf(fp.dt, 0.0f, 0.05f);

            for (const Player& ep : s.players) {
                const int eid = std::clamp(ep.id, 0, kMaxAnim - 1);
                if (!ep.alive || ep.team == myTeam || ep.id == viewer->id) {
                    enemyLabelHold_[eid] = 0.0f;
                    enemyLabelVis_[eid] = 0.0f;
                    continue;
                }
                const Vec3 ePos = ep.prevPos + (ep.pos - ep.prevPos) * fp.interp;
                const float hullH = ep.dog ? StrikeConfig::kDogHeight
                                           : lerpf(lerpf(MatchConfig::kStandHeight, MatchConfig::kCrouchHeight, ep.duck),
                                                   MatchConfig::kProneHeight, ep.prone);
                const Vec3 chest = ePos + Vec3{0.0f, hullH * 0.65f, 0.0f};
                const Vec3 head = ePos + Vec3{0.0f, hullH * 0.92f, 0.0f};
                const float dist = length(head - camPos_);

                bool acquired = false;
                if (dist >= 0.4f && dist <= maxVisDist) {
                    bool inCone = !aimOnly;
                    if (aimOnly) {
                        const float dHead = dot(camFwd, normalize(head - camPos_));
                        const float dChest = dot(camFwd, normalize(chest - camPos_));
                        inCone = (dHead >= coneCos || dChest >= coneCos);
                    }
                    if (inCone) {
                        auto segClear = [&](const Vec3& target) -> bool {
                            const Vec3 d = target - camPos_;
                            const float len = length(d);
                            if (len < 0.05f) return true;
                            const Vec3 dir = d * (1.0f / len);
                            const RayHit rh = raycastWorld(map, camPos_, dir, len, kNoPlayers, -1, nullptr, true);
                            if (rh.hit && rh.t < len - 0.18f) return false;
                            for (const SmokeCloud& sm : s.smokes) {
                                if (sm.ttl <= 0.3f) continue;
                                const float grow = clampf((sm.maxTtl - sm.ttl) / 1.3f, 0.0f, 1.0f) * clampf(sm.ttl / 2.0f, 0.0f, 1.0f);
                                const float sr = sm.radius * 0.85f * grow;
                                if (sr <= 0.1f) continue;
                                const float proj = clampf(dot(sm.center - camPos_, dir), 0.0f, len);
                                const Vec3 closest = camPos_ + dir * proj;
                                if (length(closest - sm.center) < sr) return false;
                            }
                            return true;
                        };
                        acquired = segClear(head) || segClear(chest);
                    }
                }

                if (acquired) {
                    enemyLabelHold_[eid] = std::min(1.0f, enemyLabelHold_[eid] + ldt);
                    const bool ready = !aimOnly || enemyLabelHold_[eid] >= 0.25f;
                    const float targetVis = ready ? 1.0f : 0.0f;
                    enemyLabelVis_[eid] += (targetVis - enemyLabelVis_[eid]) * (1.0f - std::exp(-ldt * 10.0f));
                } else {
                    enemyLabelHold_[eid] = std::max(0.0f, enemyLabelHold_[eid] - ldt * 2.5f);
                    enemyLabelVis_[eid] *= std::exp(-ldt * 6.0f);
                }

                if (enemyLabelVis_[eid] <= 0.02f) continue;

                float sx, sy;
                const Vec3 labelWorld = ePos + Vec3{0.0f, hullH + 0.22f, 0.0f};
                if (!worldToScreen(labelWorld, sx, sy) || sx < sc(20) || sy < sc(20) || sx > W - sc(20) || sy > H - sc(20)) continue;

                const float distFade = clampf((maxVisDist - dist) / 12.0f, 0.20f, 1.0f);
                const float fade = enemyLabelVis_[eid] * distFade * (1.0f - smokeAlpha);
                if (fade <= 0.03f) continue;

                // Subtle box-free red text + small downward chevron; reveal compact health bar only once damaged or spotted.
                const char* tag = "ENEMY";
                const float tw = textWidth(tag, tfSmall_);
                const float pw = tw + sc(8), ph = sc(16);
                const float bx = sx - pw * 0.5f;
                const float by = sy - ph - sc(6);
                textS(tag, bx, by, pw, ph, tfSmall_, rgba(1.0f, 0.28f, 0.24f, 0.86f * fade), DWRITE_TEXT_ALIGNMENT_CENTER);
                float cvY = by + ph + sc(1);
                if (ep.health < 99.5f || ep.spottedTimer > 0.0f) {
                    const float hpFrac = clampf(ep.health / 100.0f, 0.0f, 1.0f);
                    const float hbW = sc(34), hbX = sx - hbW * 0.5f, hbY = by + ph + sc(1);
                    fillRect(hbX, hbY, hbW, sc(2.2f), rgba(0.0f, 0.0f, 0.0f, 0.50f * fade));
                    if (hpFrac > 0.0f) fillRect(hbX, hbY, hbW * hpFrac, sc(2.2f), rgba(1.0f, 0.24f, 0.20f, 0.88f * fade));
                    cvY = hbY + sc(4);
                }
                line(sx - sc(3.5f), cvY, sx, cvY + sc(3.5f), rgba(1.0f, 0.26f, 0.22f, 0.85f * fade), sc(1.5f));
                line(sx + sc(3.5f), cvY, sx, cvY + sc(3.5f), rgba(1.0f, 0.26f, 0.22f, 0.85f * fade), sc(1.5f));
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
        if (scopeIn < 0.18f && !redDotAim && !fp.buyOpen) drawCrosshair(*viewer);
        if (!fp.buyOpen) {
            drawHitMarker(*viewer);
            drawDamageIndicators(*viewer);
        }
    }
    if (!fp.buyOpen && s.phase != Phase::MatchOver) drawKillToast();

    bool over = s.phase == Phase::MatchOver;
    if (!over) {
        if (s.mode == GameMode::Versus) {
            drawVersusBar(s);
            drawVersusMarkers(s, local);
        } else {
            drawTopBar(s);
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
    drawKillFeed(s, local ? local->id : -1);
    const Player* radarOwner = hudPlayer ? hudPlayer : local;
    if (radarOwner) drawRadar(s, *radarOwner, local ? local->id : -1);
    if (hudPlayer) {
        drawVitals(*hudPlayer);
        drawAmmo(*hudPlayer);
        if (!over) drawPrompts(s, *hudPlayer);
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

    if (local && !local->alive && s.phase != Phase::MatchOver) {
        float pw = sc(520), ph = sc(78);
        float px = W * 0.5f - pw * 0.5f, py = H - ph - sc(120);
        if (local->deathReport.valid) drawDeathReport(s, *local, py);
        glass(px, py, pw, ph, sc(14), 0.80f);
        const bool versus = s.mode == GameMode::Versus, respawning = s.mode == GameMode::Strike || versus;
        if (respawning && local->respawnTimer >= 0.0f) { // how long until back in
            const float delay = versus ? VersusConfig::kRespawnDelay : StrikeConfig::kRespawnDelay;
            const float f = clampf(1.0f - local->respawnTimer / delay, 0.0f, 1.0f);
            const float bw = pw - sc(80);
            fillRound(px + sc(40), py + ph - sc(10), bw, sc(4), sc(2), rgba(1, 1, 1, 0.12f));
            if (f > 0.0f) fillRound(px + sc(40), py + ph - sc(10), std::max(sc(4), bw * f), sc(4), sc(2), kAmber);
        }
        const Player* spec = findPlayer(s, fp.viewerId);
        if (spec && spec->alive && spec->id != local->id) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "SPECTATING  %s", spec->name.c_str());
            text(buf, px, py + sc(4), pw, sc(36), tfMed_, teamColor(spec->team), DWRITE_TEXT_ALIGNMENT_CENTER);
            std::string sub = "Mouse1: next player";
            if (respawning && local->respawnTimer >= 0.0f)
                sub = "Respawning in " + std::to_string(static_cast<int>(std::ceil(local->respawnTimer))) + "   \xC2\xB7   " + sub;
            text(sub, px, py + sc(38), pw, sc(26), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (respawning) {
            const bool back = local->respawnTimer >= 0.0f;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "RESPAWNING IN %d", static_cast<int>(std::ceil(std::max(0.0f, local->respawnTimer))));
            text(back ? buf : "OUT OF RESPAWNS", px, py + sc(4), pw, sc(36), tfMed_, back ? kAmber : kRed, DWRITE_TEXT_ALIGNMENT_CENTER);
            char sub[64];
            if (versus) std::snprintf(sub, sizeof(sub), back ? "%d respawn%s left after this one" : "Your team fights on without you",
                                      local->respawnsLeft, local->respawnsLeft == 1 ? "" : "s");
            else std::snprintf(sub, sizeof(sub), "%s", back ? "The squad's respawns are shared" : "The squad fights on without you");
            text(sub, px, py + sc(38), pw, sc(26), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            text("YOU ARE DEAD", px, py + sc(4), pw, sc(36), tfMed_, kRed, DWRITE_TEXT_ALIGNMENT_CENTER);
            text("Waiting for the next round", px, py + sc(38), pw, sc(26), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    if (viewer && viewer->blindTimer > 0.0f) {
        float a = clampf(viewer->blindTimer / 1.4f, 0.0f, 1.0f);
        fillRect(0, 0, W, H, rgba(1, 1, 1, a * 0.985f));
    }

    if (fp.buyOpen && local && local->alive) drawBuyMenu(s, *local, fp.mouse);
    if (s.phase == Phase::MatchOver) {
        drawScoreboard(s, local ? local->id : -1);
        drawMatchOver(s, fp.mouse);
    } else if (fp.scoreboardOpen) {
        drawScoreboard(s, local ? local->id : -1);
    }

    if (fp.mode == ScreenMode::Paused)
        drawPauseMenu(*fp.settings, fp.muted, fp.editorTest, fp.mouse, fp.netClient, fp.settingsTab, false, fp.rebindAction,
                      fp.keybindScroll, fp.levelName, fp.botBrainSummary);

    if (fp.settings && fp.settings->showFps) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f FPS", fp.fps);
        text(buf, W - sc(110), sc(2), sc(104), sc(20), tfSmall_, rgba(0.85f, 0.85f, 0.85f, 0.7f), DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
}

void Renderer::drawCrosshair(const Player& p) {
    WeaponId w = p.activeWeapon();
    const WeaponSpec& spec = getWeaponSpec(w);
    float cx = width_ * 0.5f, cy = height_ * 0.5f;
    // The centred hold's hip aim point (Player::hipAimDrop) is under the middle; aiming brings it back up.
    if (p.hipAimDrop > 0.0f && spec.magSize > 0 && spec.category != WeaponCategory::Grenade && spec.category != WeaponCategory::Bomb) {
        const float down = p.scopeLevel == 0 ? 1.0f - clampf(scopeBlend_, 0.0f, 1.0f) : 0.0f;
        cy += std::tan(p.hipAimDrop) / std::tan(viewFov(&p) * 0.5f) * (height_ * 0.5f) * down;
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
    float fov = viewFov(&p);
    float px = std::tan(spread) / std::tan(fov * 0.5f) * (height_ * 0.5f);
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
    const float maxT = hitMarkerKill_ ? 0.28f : 0.20f;
    const float f = clampf(hitMarkerT_ / maxT, 0.0f, 1.0f);
    const float a = std::min(1.0f, f * 1.45f);
    const float r0 = sc(hitMarkerHead_ ? 6.0f : 5.0f) + sc(5.0f) * f;
    const float r1 = r0 + sc(hitMarkerKill_ ? 11.0f : 8.5f);
    const float th = std::max(1.8f, sc(hitMarkerKill_ ? 2.6f : 2.1f));
    const D2D1_COLOR_F c = hitMarkerKill_ ? rgba(0.98f, 0.22f, 0.16f, a)
                           : hitMarkerHead_ ? rgba(1.0f, 0.72f, 0.18f, a)
                                            : rgba(1.0f, 1.0f, 1.0f, a);
    const D2D1_COLOR_F sh = rgba(0.0f, 0.0f, 0.0f, 0.65f * a);
    for (int k = 0; k < 4; ++k) {
        float sx = (k & 1) ? 1.0f : -1.0f;
        float sy = (k & 2) ? 1.0f : -1.0f;
        line(cx + sx * r0, cy + sy * r0, cx + sx * r1, cy + sy * r1, sh, th + 2.0f);
        line(cx + sx * r0, cy + sy * r0, cx + sx * r1, cy + sy * r1, c, th);
        if (hitMarkerHead_) {
            // Double outer chevron tick for unmistakable headshot confirmation.
            line(cx + sx * (r1 + sc(3.5f)), cy + sy * (r1 + sc(3.5f)), cx + sx * (r1 + sc(7.5f)), cy + sy * (r1 + sc(7.5f)), c, th * 0.85f);
        }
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

void Renderer::drawDeathReport(const GameState& s, const Player& local, float barTopY) {
    const Player::DeathReport& dr = local.deathReport;
    if (!dr.valid) return;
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
    float cx = W * 0.5f, cy = H * 0.5f;
    float r = H * 0.46f;
    float diag = std::sqrt(W * W + H * H);
    brush_->SetColor(rgba(0, 0, 0, alpha));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + diag * 0.5f, r + diag * 0.5f), brush_, diag);
    brush_->SetColor(rgba(0, 0, 0, 0.55f * alpha));
    d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + sc(3), r + sc(3)), brush_, sc(8));
    // Cross with a gap at the middle. The second zoom adds range marks along the arms.
    float gap = sc(scopeZoom_ >= 2 ? 3.5f : 7.0f);
    float th = std::max(1.0f, sc(1.15f));
    D2D1_COLOR_F hair = rgba(0, 0, 0, alpha);
    fillRect(0, cy - th * 0.5f, cx - gap, th, hair);
    fillRect(cx + gap, cy - th * 0.5f, W - (cx + gap), th, hair);
    fillRect(cx - th * 0.5f, 0, th, cy - gap, hair);
    fillRect(cx - th * 0.5f, cy + gap, th, H - (cy + gap), hair);
    // Illuminated center dot (Green or Red per gun selection) right inside the scope crosshair gap.
    const float u = std::max(1.0f, H / 900.0f);
    const D2D1_COLOR_F glow = redDot ? rgba(1.0f, 0.12f, 0.06f, 0.24f * alpha) : rgba(0.16f, 1.0f, 0.30f, 0.24f * alpha);
    const D2D1_COLOR_F mid = redDot ? rgba(1.0f, 0.16f, 0.08f, 0.95f * alpha) : rgba(0.22f, 1.0f, 0.36f, 0.95f * alpha);
    const D2D1_COLOR_F core = redDot ? rgba(1.0f, 0.78f, 0.68f, alpha) : rgba(0.78f, 1.0f, 0.82f, alpha);
    fillCircle(cx, cy, 4.2f * u, glow);
    fillCircle(cx, cy, 2.0f * u, mid);
    fillCircle(cx, cy, 0.9f * u, core);
    if (scopeZoom_ >= 2) {
        float dot = std::max(2.0f, sc(2.0f));
        for (int i = 1; i <= 4; ++i) {
            float d = gap + sc(18.0f) * static_cast<float>(i);
            fillRect(cx - d - dot * 0.5f, cy - dot * 0.5f, dot, dot, hair);
            fillRect(cx + d - dot * 0.5f, cy - dot * 0.5f, dot, dot, hair);
            fillRect(cx - dot * 0.5f, cy - d - dot * 0.5f, dot, dot, hair);
            fillRect(cx - dot * 0.5f, cy + d - dot * 0.5f, dot, dot, hair);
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

void Renderer::drawTopBar(const GameState& s) {
    float W = float(width_);
    float cx = W * 0.5f;
    float y = sc(8);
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
    char buf[48];
    std::snprintf(buf, sizeof(buf), "ROUND %d  ·  FIRST TO %d", s.round, s.roundsToWin);
    textS(buf, cx - sc(200), y + th + sc(2), sc(400), sc(22), tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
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

void Renderer::drawRadar(const GameState& s, const Player& viewer, int localId) {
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
    for (const auto& site : map.sites) {
        if (s.mode == GameMode::Versus && s.versus.objective != Objective::Bomb) break;
        std::string lbl(1, site.label);
        text(lbl, rx(site.x) - sc(20), ry(site.z) - sc(20), sc(40), sc(40), tfLarge_, rgba(0.95f, 0.45f, 0.25f, 0.75f),
             DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    const Player* local = findPlayer(s, localId);
    Team myTeam = local ? local->team : viewer.team;
    // Bomb
    const BombInfo& bomb = s.bomb;
    bool showBomb = bomb.state == BombState::Planted || (bomb.state == BombState::Dropped && myTeam == Team::T);
    if (showBomb) {
        float bx = rx(bomb.pos.x), by = ry(bomb.pos.z);
        float pulse = bomb.state == BombState::Planted ? 0.5f + 0.5f * std::sin(s.time * 8.0f) : 1.0f;
        fillRect(bx - sc(6), by - sc(5), sc(12), sc(10), rgba(0.9f, 0.25f * pulse, 0.1f, 1));
    }
    for (const Player& p : s.players) {
        if (!p.alive) {
            if (p.team == myTeam) {
                float px = rx(p.pos.x), py = ry(p.pos.z);
                line(px - sc(4), py - sc(4), px + sc(4), py + sc(4), rgba(0.8f, 0.2f, 0.2f, 0.8f), sc(2));
                line(px - sc(4), py + sc(4), px + sc(4), py - sc(4), rgba(0.8f, 0.2f, 0.2f, 0.8f), sc(2));
            }
            continue;
        }
        bool friendly = p.team == myTeam;
        if (!friendly && p.spottedTimer <= 0.0f) continue;
        float px = rx(p.pos.x), py = ry(p.pos.z);
        D2D1_COLOR_F c = friendly ? teamColor(p.team) : kRed;
        bool isViewer = p.id == viewer.id;
        float r = isViewer ? sc(6) : sc(5);
        Vec3 d = anglesToDir(p.yaw, 0.0f);
        if (friendly) line(px, py, px + d.x * sc(13), py - d.z * sc(13), rgba(c.r, c.g, c.b, 0.9f), sc(2));
        fillCircle(px, py, r + 1.5f, rgba(0, 0, 0, 0.8f));
        fillCircle(px, py, r, isViewer ? kWhite : c);
        if (friendly && myTeam == Team::T && bomb.state == BombState::Carried && bomb.carrierId == p.id) {
            brush_->SetColor(rgba(0.95f, 0.3f, 0.1f, 1));
            d2dRt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), r + sc(3), r + sc(3)), brush_, sc(2));
        }
    }

    // Money (classic rounds only: nothing is bought with the free arsenal) and where the viewer is, under the radar.
    float y = y0 + boxH + pad + sc(10);
    if (local && !s.freeArsenal) {
        textS(money(local->money), x0, y, sc(200), sc(40), tfLarge_, kGreen);
        if (local->alive && canPlayerBuy(s, *local)) {
            fillRound(x0 + sc(160), y + sc(8), sc(54), sc(26), sc(6), rgba(0.2f, 0.6f, 0.25f, 0.85f));
            text("BUY", x0 + sc(160), y + sc(8), sc(54), sc(26), tfSmall_, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        y += sc(40);
    }
    std::string place = getCalloutAt(map, viewer.pos.x, viewer.pos.z);
    if (place == "T Spawn" || place == "CT Spawn") {
        place = std::string(teamName(place[0] == 'T' ? Team::T : Team::CT)) + " Spawn";
    }
    if (!place.empty()) {
        const float pw = textWidth(place, tfBody_) + sc(36), ph = sc(30);
        glass(x0 - pad, y, pw, ph, ph * 0.5f, 0.70f);
        fillCircle(x0 + sc(6), y + ph * 0.5f, sc(3.5f), kAmber);
        text(place, x0 + sc(16), y, pw - sc(16), ph, tfBody_, kWhite);
    }
}

void Renderer::drawVitals(const Player& p) {
    const float H = float(height_);
    const float pw = sc(360), ph = sc(70);
    const float x = sc(16), y = H - ph - sc(16);
    glass(x, y, pw, ph, sc(12), 0.74f);
    const float half = pw * 0.5f;

    // Health: a cross, the number, and a bar (amber when hurt, red when low).
    const float hp = clampf(p.health / 100.0f, 0.0f, 1.0f);
    const D2D1_COLOR_F hc = p.health <= 20.0f ? kRed : (p.health <= 50.0f ? kAmber : kWhite);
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
        int mag = p.activeSlot == WeaponSlot::Primary ? p.primaryMag : p.secondaryMag;
        int res = p.activeSlot == WeaponSlot::Primary ? p.primaryReserve : p.secondaryReserve;
        const bool low = mag <= spec.magSize / 5;
        const D2D1_COLOR_F mc = low ? kRed : kWhite;
        text(spec.name, x + sc(18), y + sc(8), pw - sc(150), sc(22), tfSmall_, kDim);
        text(std::to_string(mag), x + pw - sc(170), y - sc(4), sc(100), sc(60), tfHuge_, mc, DWRITE_TEXT_ALIGNMENT_TRAILING);
        text("/ " + std::to_string(res), x + pw - sc(66), y + sc(10), sc(60), sc(40), tfMed_, kDim);
        // The magazine as pips (one per round; a bar for big magazines).
        const float bx = x + sc(18), by = y + ph - sc(18), bw = pw - sc(190);
        const float frac = clampf(float(mag) / float(spec.magSize), 0.0f, 1.0f);
        if (spec.magSize <= 12) {
            const float gap = sc(2), pipW = (bw - gap * (spec.magSize - 1)) / spec.magSize;
            for (int i = 0; i < spec.magSize; ++i)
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

    // Active tactical gear pills (Flashlight, Laser, NVG) neatly above the ammo pill using live bound key names.
    {
        const std::string kFlash = activeBinds_ ? keyName(activeBinds_->key(BindAction::Flashlight)) : "T";
        const std::string kLaser = activeBinds_ ? keyName(activeBinds_->key(BindAction::Laser)) : "L";
        const std::string kNvg = activeBinds_ ? keyName(activeBinds_->key(BindAction::NightVision)) : "N";
        struct Tag { std::string txt; D2D1_COLOR_F col; bool on; };
        const Tag tags[3] = {
            {"FLASH [" + kFlash + "]", kAmber, flashlightOn_},
            {"LASER [" + kLaser + "]", kGreen, laserOn_},
            {"NVG [" + kNvg + "]",     kCyan,  nvgOn_},
        };
        float tx = x + pw;
        const float ty = y - sc(26);
        const float th = sc(20);
        for (int i = 2; i >= 0; --i) {
            if (!tags[i].on) continue;
            float tw = textWidth(tags[i].txt, tfSmall_) + sc(16);
            tx -= tw;
            glass(tx, ty, tw, th, sc(6), 0.78f);
            text(tags[i].txt, tx, ty, tw, th, tfSmall_, tags[i].col, DWRITE_TEXT_ALIGNMENT_CENTER);
            tx -= sc(6);
        }
    }
}

void Renderer::drawPrompts(const GameState& s, const Player& p) {
    float W = float(width_), H = float(height_);
    const GameMap& map = getGameMap();
    std::string prompt;
    float progress = -1.0f;
    std::string progressLabel;

    const std::string useKey = activeBinds_ ? keyName(activeBinds_->key(BindAction::Use)) : "E";
    const std::string fireKey = activeBinds_ ? keyName(activeBinds_->key(BindAction::Fire)) : "LMB";
    const std::string buyKey = activeBinds_ ? keyName(activeBinds_->key(BindAction::Loadout)) : "B";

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
        {"GRENADES", {WeaponId::HeGrenade, WeaponId::Flashbang, WeaponId::SmokeGrenade, WeaponId::Molotov, WeaponId::Incendiary}},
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

void Renderer::drawScoreboard(const GameState& s, int localId) {
    float W = float(width_), H = float(height_);
    const bool versus = s.mode == GameMode::Versus;
    const bool history = !versus || s.versus.objective == Objective::Bomb; // the strip of past rounds
    int count[2] = {0, 0};
    for (const Player& p : s.players) ++count[sideIndex(p.team)];
    // Full teams get tighter rows, so 24 players fit on the screen.
    const float rowH = count[0] + count[1] > 16 ? sc(23) : (count[0] + count[1] > 10 ? sc(28) : sc(34));
    const float pw = sc(980);
    const float ph = sc(124) + rowH * (count[0] + count[1]) + rowH * 2 + sc(40) + (history ? sc(40) : 0.0f);
    const float px = W * 0.5f - pw * 0.5f, py = std::max(sc(70), H * 0.5f - ph * 0.5f - sc(20));
    glass(px, py, pw, ph, sc(14), 0.90f);
    const Player* local = findPlayer(s, localId);
    Team myTeam = local ? local->team : Team::T;

    fillRect(px + sc(28), py + sc(22), sc(40), sc(4), kAmber);
    fillRect(px + sc(72), py + sc(22), sc(12), sc(4), kCyan);
    char buf[128];
    if (versus && s.versus.objective == Objective::Flag) std::snprintf(buf, sizeof(buf), "Capture the Flag");
    else if (versus && s.versus.objective == Objective::Points) std::snprintf(buf, sizeof(buf), "Team Points  \xC2\xB7  First to %d", VersusConfig::kPointsToWin);
    else if (versus) std::snprintf(buf, sizeof(buf), "Bomb  \xC2\xB7  Round %d", s.round);
    else std::snprintf(buf, sizeof(buf), "Competitive  \xC2\xB7  Round %d", s.round);
    text(buf, px + sc(28), py + sc(30), pw, sc(40), tfLarge_, kWhite);
    text(getGameMap().name, px, py + sc(38), pw - sc(28), sc(30), tfBody_, kDim, DWRITE_TEXT_ALIGNMENT_TRAILING);

    float colName = px + sc(60), colMoney = px + sc(470), colK = px + sc(600), colA = px + sc(680), colD = px + sc(760),
          colS = px + sc(850);
    float y = py + sc(84);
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

    // Round history strip (rounds only)
    if (!history) return;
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

void Renderer::drawMatchOver(const GameState& s, POINT mouse) {
    float W = float(width_);
    const Player* local = humanPlayer(s);
    bool won = local && local->team == s.matchWinner && !s.matchDraw;
    const float pw = sc(640), ph = sc(190);
    const float px = W * 0.5f - pw * 0.5f, py = sc(12);
    glass(px, py, pw, ph, sc(14), 0.92f);
    const D2D1_COLOR_F wc = s.matchDraw ? kAmber : (won ? kGreen : kRed);
    fillRound(px + pw * 0.5f - sc(40), py + sc(14), sc(80), sc(4), sc(2), wc);
    text(s.matchDraw ? "DRAW" : (won ? "VICTORY" : "DEFEAT"), px, py + sc(14), pw, sc(70), tfHuge_, wc, DWRITE_TEXT_ALIGNMENT_CENTER);
    char buf[128];
    if (s.mode == GameMode::Versus) {
        const RoundEndReason why = s.roundHistory.empty() ? RoundEndReason::None : s.roundHistory.back().reason;
        const char* unit = s.versus.objective == Objective::Flag ? "captures" : (s.versus.objective == Objective::Bomb ? "rounds" : "points");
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
    menuButton(bx, by, bw, bh, "PLAY AGAIN", {UiAction::RestartMatch, 0}, mouse, 1, tfMed_);
    menuButton(bx + bw + gap, by, bw, bh, "MAIN MENU", {UiAction::ReturnToMenu, 0}, mouse, 0, tfMed_);
}

void Renderer::drawPauseMenu(const UiSettings& settings, bool muted, bool editorTest, POINT mouse, bool netClient,
                             int settingsTab, bool fromMainMenu, int rebindAction, float keybindScroll,
                             const std::string& levelName, const std::string& botBrainSummary) {
    const float W = float(width_), H = float(height_);
    // In Menu Design (tab 3) keep the surrounding backdrop lighter so changes to characters, wraps, blur & darkness are visible live!
    fillRect(0, 0, W, H, rgba(0.008f, 0.010f, 0.012f, (fromMainMenu && settingsTab == 3) ? 0.36f : 0.80f));
    fillGradient(0, 0, W, H * 0.5f, rgba(0, 0, 0, 0.30f), rgba(0, 0, 0, 0.0f), true);
    const float pw = sc(1080), ph = sc(740);
    const float px = W * 0.5f - pw * 0.5f, py = H * 0.5f - ph * 0.5f;
    glass(px, py, pw, ph, sc(14), 0.94f);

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

    // Right: tabbed settings (GRAPHICS | CONTROLS | GAME & AUDIO | MENU DESIGN).
    const float rx = px + sc(404), rw = pw - sc(404) - sc(36);
    const float tabGap = sc(6), tabW = (rw - tabGap * 3.0f) / 4.0f;
    menuButton(rx, py + sc(28), tabW, sc(42), "GRAPHICS", {UiAction::SettingsTab, 1}, mouse, settingsTab == 1 ? 2 : 0, tfSmall_);
    menuButton(rx + (tabW + tabGap), py + sc(28), tabW, sc(42), "CONTROLS", {UiAction::SettingsTab, 2}, mouse, settingsTab == 2 ? 2 : 0, tfSmall_);
    menuButton(rx + (tabW + tabGap) * 2.0f, py + sc(28), tabW, sc(42), "GAME & AUDIO", {UiAction::SettingsTab, 0}, mouse, settingsTab == 0 ? 2 : 0,
               tfSmall_);
    menuButton(rx + (tabW + tabGap) * 3.0f, py + sc(28), tabW, sc(42), "MENU DESIGN", {UiAction::SettingsTab, 3}, mouse, settingsTab == 3 ? 2 : 0,
               tfSmall_);

    const float rowH = sc(48), gap = sc(7);
    float ry = py + sc(84);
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
        const float vw = std::max(sc(96), textWidth(value, tfBody_) + sc(28)), vh = sc(30);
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

        toggle("Gun reflections", settings.gunReflections ? "ON" : "OFF", settings.gunReflections, {UiAction::ToggleGunReflections, 0});
        toggle("VSync", settings.vsync ? "ON" : "OFF", settings.vsync, {UiAction::ToggleVsync, 0});
        toggle("FPS counter", settings.showFps ? "ON" : "OFF", settings.showFps, {UiAction::ToggleFps, 0});
    } else if (settingsTab == 2) {
        // Scrollable Keybindings Editor (keyboard + mouse buttons, auto-swaps conflicts, persisted in settings.txt).
        const float listY = py + sc(84);
        const float listH = ph - sc(84) - sc(74);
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
                               ? "Press any keyboard key or mouse button  \xC2\xB7  Esc to cancel"
                               : "Click an action to rebind  \xC2\xB7  Scroll for all controls  \xC2\xB7  Conflicts auto-swap";
        text(hint, rx + sc(4), footY, rw - sc(184), sc(36), tfSmall_, rebindAction >= 0 ? kAmber : kFaintHud);
        menuButton(rx + rw - sc(172), footY, sc(172), sc(36), "RESET DEFAULTS", {UiAction::ResetKeybinds, 0}, mouse, 0, tfSmall_);
    } else if (settingsTab == 3) {
        // ---- Menu Design: Independent Menu Players, Weapons, Wraps, Poses, Rotation & Custom Backdrop ----
        const float mRowH = sc(34), mGap = sc(4), mBsz = sc(28);
        auto mRowBg = [&]() { fillRound(rx, ry, rw, mRowH, sc(7), rgba(1, 1, 1, 0.035f)); };
        auto subHead = [&](const char* hdr) {
            fillRect(rx + sc(4), ry + sc(7), sc(14), sc(2.5f), kAmber);
            text(hdr, rx + sc(24), ry, rw - sc(24), sc(18), tfSmall_, kAmber);
            ry += sc(21);
        };
        auto cycleStep = [&](const char* label, const std::string& val, UiAction prevAct, UiAction nextAct) {
            mRowBg();
            text(label, rx + sc(14), ry, sc(195), mRowH, tfSmall_, kWhite);
            const float vw2 = sc(250);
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
            text("Pose & Angle", rx + sc(14), ry, sc(150), mRowH, tfSmall_, kWhite);
            const float px2 = re - mBsz;
            const float angW = sc(64);
            const float angX = px2 - sc(4) - angW;
            const float mx2 = angX - sc(4) - mBsz;
            menuButton(mx2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, "<", yawPrev, mouse, 0, tfSmall_);
            menuButton(px2, ry + (mRowH - mBsz) * 0.5f, mBsz, mBsz, ">", yawNext, mouse, 0, tfSmall_);
            std::snprintf(buf, sizeof(buf), "%+d\xC2\xB0", yawDeg);
            text(buf, angX, ry, angW, mRowH, tfSmall_, kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
            // Compact 4-button pose bar
            const float poseX = rx + sc(170), poseAvail = mx2 - poseX - sc(12);
            const float pGap = sc(4), pW = (poseAvail - pGap * 3.0f) / 4.0f;
            const int curPose = std::clamp(poseIdx, 0, 3);
            for (int pi = 0; pi < 4; ++pi) {
                menuButton(poseX + pi * (pW + pGap), ry + (mRowH - mBsz) * 0.5f, pW, mBsz, kPoseNames[pi],
                           {poseAct.type, pi}, mouse, curPose == pi ? 2 : 0, tfSmall_);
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

        subHead("REAR MENU PLAYER (LOCKED INDEPENDENT OF PLAYABLE OPERATOR)");
        cycleStep("Character", opLabel(settings.menuHeroRear, false), {UiAction::MenuHeroRear, -1}, {UiAction::MenuHeroRear, 1});
        cycleStep("Weapon", gunLabel(settings.menuRearWeapon), {UiAction::MenuRearWeapon, -1}, {UiAction::MenuRearWeapon, 1});
        cycleStep("Weapon wrap / skin", finishLabel(std::max(0, settings.menuRearSkin), settings.wraps),
                  {UiAction::MenuRearSkin, -1}, {UiAction::MenuRearSkin, 1});
        poseYawRow(settings.menuRearPose, settings.menuRearYaw, {UiAction::MenuRearPose, 0},
                   {UiAction::MenuRearYaw, -15}, {UiAction::MenuRearYaw, 15});

        ry += sc(5);
        subHead("FRONT MENU PLAYER (LOCKED INDEPENDENT OF PLAYABLE OPERATOR)");
        cycleStep("Character", opLabel(settings.menuHeroFront, true), {UiAction::MenuHeroFront, -1}, {UiAction::MenuHeroFront, 1});
        cycleStep("Weapon", gunLabel(settings.menuFrontWeapon), {UiAction::MenuFrontWeapon, -1}, {UiAction::MenuFrontWeapon, 1});
        cycleStep("Weapon wrap / skin", finishLabel(std::max(0, settings.menuFrontSkin), settings.wraps),
                  {UiAction::MenuFrontSkin, -1}, {UiAction::MenuFrontSkin, 1});
        poseYawRow(settings.menuFrontPose, settings.menuFrontYaw, {UiAction::MenuFrontPose, 0},
                   {UiAction::MenuFrontYaw, -15}, {UiAction::MenuFrontYaw, 15});

        ry += sc(5);
        subHead("BACKGROUND IMAGE, BLUR & DARKNESS");
        {
            mRowBg();
            text("Background image", rx + sc(14), ry, sc(165), mRowH, tfSmall_, kWhite);
            std::string bgLabel = "DEFAULT BATTLEFIELD";
            if (!settings.menuBgPath.empty()) {
                size_t sl = settings.menuBgPath.find_last_of("\\/");
                bgLabel = sl == std::string::npos ? settings.menuBgPath : settings.menuBgPath.substr(sl + 1);
            }
            text(bgLabel, rx + sc(180), ry, rw - sc(420), mRowH, tfSmall_, kDim);
            menuButton(re - sc(222), ry + (mRowH - mBsz) * 0.5f, sc(130), mBsz, "CHOOSE IMAGE", {UiAction::MenuBgPick, 0}, mouse, 2, tfSmall_);
            menuButton(re - sc(84), ry + (mRowH - mBsz) * 0.5f, sc(84), mBsz, "DEFAULT", {UiAction::MenuBgReset, 0}, mouse, 0, tfSmall_,
                       !settings.menuBgPath.empty());
            ry += mRowH + mGap;
        }
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(clampf(settings.menuBgBlur, 0.0f, 1.0f) * 100.0f)));
        compactBar("Background blur", buf, clampf(settings.menuBgBlur, 0.0f, 1.0f), {UiAction::MenuBgBlur, -1}, {UiAction::MenuBgBlur, 1});

        const float darkNorm = clampf(settings.menuBgDarkness / 0.90f, 0.0f, 1.0f);
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(clampf(settings.menuBgDarkness, 0.0f, 0.90f) * 100.0f)));
        compactBar("Background darkness", buf, darkNorm, {UiAction::MenuBgDark, -1}, {UiAction::MenuBgDark, 1});

        const float footY = py + ph - sc(50);
        fillRect(rx, footY - sc(8), rw, 1.0f, kEdge);
        text("Menu players & weapons stay fixed when you change your playable operator", rx + sc(4), footY, rw - sc(200), sc(34),
             tfSmall_, kFaintHud);
        menuButton(rx + rw - sc(188), footY, sc(188), sc(34), "RESET MENU DESIGN", {UiAction::MenuDesignReset, 0}, mouse, 0, tfSmall_);
    } else {
        const float gRowH = sc(40), gGap = sc(5), gBsz = sc(30);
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
        gToggle("Gun position", settings.centredGun ? "CENTRE" : "RIGHT", settings.centredGun, {UiAction::ToggleGunPosition, 0});
        gToggle("Corner slice", settings.cornerSlice ? "AUTO" : "OFF", settings.cornerSlice, {UiAction::ToggleCornerSlice, 0});
        static const char* kEnemyLbls[3] = {"OFF", "AIM ONLY", "ALWAYS"};
        const int elm = std::clamp(settings.enemyLabelMode, 0, 2);
        gToggle("Enemy labels", kEnemyLbls[elm], elm > 0, {UiAction::CycleEnemyLabels, 0});

        // ---- Bot AI Skill & Per-Map Bot Training ----
        static const char* kBotSkills[4] = {"RECRUIT", "VETERAN", "ELITE", "SPEC OPS"};
        gToggle("Bot skill tier", kBotSkills[std::clamp(settings.botSkill, 0, 3)], settings.botSkill >= 2, {UiAction::CycleBotSkill, 0});
        {
            const float cardH = sc(66);
            fillRound(rx, ry, rw, cardH, sc(9), rgba(0.98f, 0.64f, 0.16f, 0.08f));
            strokeRound(rx + 0.5f, ry + 0.5f, rw - 1, cardH - 1, sc(9), rgba(0.98f, 0.64f, 0.16f, 0.35f));
            std::string mapLbl = levelName.empty() ? "ACTIVE MAP" : levelName;
            for (char& c : mapLbl) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            text("BOT MAP TRAINING  \xC2\xB7  " + mapLbl, rx + sc(16), ry + sc(8), rw - sc(244), sc(20), tfSmall_, kAmber);
            const std::string stats = botBrainSummary.empty() ? "Untrained \xE2\x80\x94 click TRAIN BOTS to teach lanes & cover"
                                                              : botBrainSummary;
            text(stats, rx + sc(16), ry + sc(30), rw - sc(244), sc(28), tfSmall_, kDim);
            menuButton(rx + rw - sc(214), ry + sc(12), sc(198), sc(42), "TRAIN BOTS (+6 RDS)", {UiAction::TrainBotsOnMap, 0}, mouse, 1, tfSmall_);
            ry += cardH + gGap;
        }
        gToggle("Gun reflections", settings.gunReflections ? "ON" : "OFF", settings.gunReflections, {UiAction::ToggleGunReflections, 0});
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
    const float cx = W * 0.5f, y = sc(12), tw = sc(116), th = sc(54), sw = sc(100), gap = sc(6);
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
    } else {
        std::snprintf(buf, sizeof(buf), "FIRST TEAM TO %d  \xC2\xB7  A KILL SCORES %d", VersusConfig::kPointsToWin, V.killPoints);
        line = buf;
    }
    if (me) {
        std::snprintf(buf, sizeof(buf), "  \xC2\xB7  %d RESPAWN%s LEFT", me->respawnsLeft, me->respawnsLeft == 1 ? "" : "S");
        line += buf;
    }
    const float lw = textWidth(line, tfSmall_) + sc(32), lh = sc(28), ly = y + th + sc(8);
    glass(cx - lw * 0.5f, ly, lw, lh, lh * 0.5f, 0.66f);
    text(line, cx - lw * 0.5f, ly, lw, lh, tfSmall_, lc, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (s.enemyHoldFire) {
        const std::string hold = "TEST PLAY  \xC2\xB7  ENEMIES HOLD FIRE";
        const float hw = textWidth(hold, tfSmall_) + sc(32), hy = ly + lh + sc(6);
        glass(cx - hw * 0.5f, hy, hw, lh, lh * 0.5f, 0.66f);
        text(hold, cx - hw * 0.5f, hy, hw, lh, tfSmall_, kAmber, DWRITE_TEXT_ALIGNMENT_CENTER);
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
    }
}

} // namespace us
