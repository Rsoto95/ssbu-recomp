/* ad_banner.inc - (2026-12-08, owner: "a big banner in the game that says sign up for Thursday's tournament at 8 pm, a pretty
 * one"; "make the banner reusable for other announcements") THE MAIN MENU'S BANNERS, included by menu.cpp after the
 * Tournament screen (it draws with the same hs_* helpers, the game's font and pictures).
 *
 * The lobby sends them with the tournaments' state ("an" lines, NetTourney ads: tools/net/tournament.py ads_for): the
 * organizers write them on the tournaments web page (a title, a line, up to 3 chips, a time, a colour, a picture, a
 * tournament), and a tournament with a start time makes its own while its sign-ups are open (its prizes as the chips).
 *
 * On the main menu only (no screen of ours open, no fight): big at the top for AD_BIG_S seconds each time the main menu
 * comes back, then a small ribbon at the top right that stays. Several: one after the other (AD_TURN_S each). A time is
 * shown in this PC's own time, in Spanish, with a countdown. A banner of a tournament says how to sign up (the main
 * menu's Tournament item, or F3; the screen then opens on that tournament: A signs up) and, once the player is in, that
 * it is. SSBU_ADS=0: none. Takes no input. */
#define AD_BIG_S 14.0
#define AD_TURN_S 8.0
static double g_ad_menu_at = -1;                        /* when the main menu came back (the big banner's clock); -1: not on it */

static int ads_on(void) {                               /* a banner to draw this frame (keeps the overlay's frame on) */
    static int off = -1;
    if (off < 0) { const char *e = getenv("SSBU_ADS"); off = e && e[0] == '0'; }
    if (off || g_ts.nads <= 0 || g_open || g_hall_open || g_t_open || g_room_open || g_rs_open || hall_hud_on()) return 0;
    if (!match_start_on_main_menu() || dm_fight_on() || net_tourney_in_match()) return 0;
    return 1;
}
static void ad_style(const char *s, ImU32 *top, ImU32 *bot, ImU32 *edge, ImU32 *ring) {      /* the colour of a banner */
    if (!strcmp(s, "red"))         { *top = IM_COL32(170, 28, 40, 250);  *bot = IM_COL32(60, 6, 14, 250);  *edge = IM_COL32(255, 120, 90, 255);  *ring = IM_COL32(90, 8, 16, 255); }
    else if (!strcmp(s, "blue"))   { *top = IM_COL32(30, 70, 190, 250);  *bot = IM_COL32(8, 16, 60, 250);  *edge = IM_COL32(110, 190, 255, 255); *ring = IM_COL32(10, 24, 80, 255); }
    else if (!strcmp(s, "green"))  { *top = IM_COL32(24, 140, 70, 250);  *bot = IM_COL32(4, 44, 22, 250);  *edge = IM_COL32(120, 240, 150, 255); *ring = IM_COL32(6, 60, 30, 255); }
    else if (!strcmp(s, "purple")) { *top = IM_COL32(120, 40, 190, 250); *bot = IM_COL32(36, 8, 66, 250);  *edge = IM_COL32(220, 150, 255, 255); *ring = IM_COL32(50, 12, 90, 255); }
    else                           { *top = IM_COL32(150, 96, 10, 250);  *bot = IM_COL32(48, 22, 4, 250);  *edge = IM_COL32(255, 210, 90, 255);  *ring = IM_COL32(80, 40, 4, 255); }      /* gold */
}
/* the time of a banner in Spanish, this PC's own time: "JUEVES 10 DE DICIEMBRE · 8:00 PM" (big) / "jue 10 dic, 8:00 PM"
 * (short), "HOY" / "MAÑANA" when it is; left: "FALTAN 2 D 3 H" ... "¡AHORA!" */
static void ad_when(long long when, char *big, size_t nb, char *brief, size_t nbr, char *left, size_t nl) {
    static const char *const days[] = {"DOMINGO", "LUNES", "MARTES", "MIÉRCOLES", "JUEVES", "VIERNES", "SÁBADO"};
    static const char *const sdays[] = {"dom", "lun", "mar", "mié", "jue", "vie", "sáb"};
    static const char *const months[] = {"ENERO", "FEBRERO", "MARZO", "ABRIL", "MAYO", "JUNIO", "JULIO", "AGOSTO", "SEPTIEMBRE", "OCTUBRE", "NOVIEMBRE", "DICIEMBRE"};
    static const char *const smonths[] = {"ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sep", "oct", "nov", "dic"};
    time_t st = (time_t)when, nw = time(NULL); struct tm lt, ln;
#ifdef _WIN32
    localtime_s(&lt, &st); localtime_s(&ln, &nw);
#else
    localtime_r(&st, &lt); localtime_r(&nw, &ln);
#endif
    char hm[24]; int h12 = lt.tm_hour % 12 ? lt.tm_hour % 12 : 12;
    if (lt.tm_min) snprintf(hm, sizeof hm, "%d:%02d %s", h12, lt.tm_min, lt.tm_hour < 12 ? "AM" : "PM");
    else snprintf(hm, sizeof hm, "%d %s", h12, lt.tm_hour < 12 ? "AM" : "PM");
    struct tm tmr = ln; tmr.tm_mday += 1; tmr.tm_hour = 12; time_t tt = mktime(&tmr);
#ifdef _WIN32
    localtime_s(&tmr, &tt);
#else
    localtime_r(&tt, &tmr);
#endif
    int today = lt.tm_year == ln.tm_year && lt.tm_yday == ln.tm_yday, tomorrow = lt.tm_year == tmr.tm_year && lt.tm_yday == tmr.tm_yday;
    if (today) snprintf(big, nb, "HOY \xC2\xB7 %s", hm);
    else if (tomorrow) snprintf(big, nb, "MAÑANA %s \xC2\xB7 %s", days[lt.tm_wday], hm);
    else snprintf(big, nb, "%s %d DE %s \xC2\xB7 %s", days[lt.tm_wday], lt.tm_mday, months[lt.tm_mon], hm);
    snprintf(brief, nbr, "%s %s", today ? "hoy" : tomorrow ? "mañana" : sdays[lt.tm_wday], hm);
    if (!today && !tomorrow) snprintf(brief, nbr, "%s %d %s, %s", sdays[lt.tm_wday], lt.tm_mday, smonths[lt.tm_mon], hm);
    long long s = when - (long long)nw;
    if (s > 86400) snprintf(left, nl, "FALTAN %lld D %lld H", s / 86400, s % 86400 / 3600);
    else if (s > 3600) snprintf(left, nl, "FALTAN %lld H %lld MIN", s / 3600, s % 3600 / 60);
    else if (s > 60) snprintf(left, nl, "FALTAN %lld MIN", (s + 59) / 60);
    else if (s > 0) snprintf(left, nl, "FALTAN %lld S", s);
    else snprintf(left, nl, "¡AHORA!");
}
static void ad_star(ImDrawList *dl, ImVec2 c, float r, ImU32 col, float spin) {      /* a five-pointed star */
    ImVec2 p[10];
    for (int i = 0; i < 10; i++) { float a = spin - 1.5707963f + i * 0.6283185f, rr = i % 2 ? r * 0.45f : r; p[i] = ImVec2(c.x + cosf(a) * rr, c.y + sinf(a) * rr); }
    for (int i = 0; i < 10; i += 2) dl->AddTriangleFilled(p[(i + 9) % 10], p[i], p[(i + 1) % 10], col);
    for (int i = 1; i < 10; i += 2) dl->AddTriangleFilled(c, p[i], p[(i + 2) % 10], col);
}
static ImU32 ad_chip_col(const char *t, ImU32 edge) {   /* the prizes' chips: gold, silver, bronze */
    if (!strncmp(t, "1\xC2\xBA", 3)) return IM_COL32(255, 200, 50, 255);
    if (!strncmp(t, "2\xC2\xBA", 3)) return IM_COL32(205, 212, 225, 255);
    if (!strncmp(t, "3\xC2\xBA", 3)) return IM_COL32(215, 140, 80, 255);
    return edge;
}
static void draw_ads(void) {
    static int logged_id = -1;
    int on = ads_on();
    double now = ImGui::GetTime();
    if (!on) { if (!match_start_on_main_menu()) g_ad_menu_at = -1; return; }
    if (g_ad_menu_at < 0) g_ad_menu_at = now;            /* (the main menu came back: big again) */
    NetTourney &t = g_ts;
    int n = t.nads < NET_ADS ? t.nads : NET_ADS;
    double since = now - g_ad_menu_at;
    int k = (int)(since / AD_TURN_S) % n;
    const NetAd &ad = t.ads[k];
    if (logged_id != ad.id) { logged_id = ad.id; printf("menu: banner %d \"%s\" (tournament %d, signed up %d)\n", ad.id, ad.title, ad.tid, ad.signed_up); fflush(stdout); }
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *f = g_font_game ? g_font_game : ImGui::GetFont(), *F = g_font_game_big ? g_font_game_big : f;
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    ImU32 top, bot, edge, ring; ad_style(ad.style, &top, &bot, &edge, &ring);
    const ImU32 white = IM_COL32(250, 250, 255, 255), green = IM_COL32(96, 230, 120, 255);
    char big[96], brief[64], left[48], cut[200];
    if (ad.when) ad_when(ad.when, big, sizeof big, brief, sizeof brief, left, sizeof left); else big[0] = brief[0] = left[0] = 0;
    const char *art_id = NULL; int art_kind = ART_STAGE;
    if (!strncmp(ad.art, "stage:", 6)) art_id = ad.art + 6; else if (!strncmp(ad.art, "fighter:", 8)) { art_id = ad.art + 8; art_kind = ART_WIDE; }
    double ph = fmod(since, AD_TURN_S);
    float in = ph < 0.35 ? (float)(ph / 0.35) : 1.0f;      /* each banner slides in */
    float ease = 1.0f - (1.0f - in) * (1.0f - in) * (1.0f - in);
    if (since < AD_BIG_S) {
        /* ---- the big banner, at the top */
        float bw = W * 0.64f, bh = H * 0.215f, k_ = bh * 0.22f;
        float fall = since < 0.5 ? (float)(1.0 - since / 0.5) : 0.0f;                     /* (it drops in when the menu comes back) */
        float x0 = (W - bw) * 0.5f, y0 = H * 0.03f - fall * fall * bh * 1.3f;
        float alpha = since > AD_BIG_S - 0.5 ? (float)((AD_BIG_S - since) / 0.5) : 1.0f;
        ImVec2 a(x0, y0), b(x0 + bw, y0 + bh);
        hs_slant(dl, ImVec2(a.x + bh * 0.06f, a.y + bh * 0.08f), ImVec2(b.x + bh * 0.06f, b.y + bh * 0.08f), k_, hs_alpha(IM_COL32(0, 0, 0, 120), alpha), hs_alpha(IM_COL32(0, 0, 0, 160), alpha));      /* shadow */
        hs_slant(dl, a, b, k_, hs_alpha(top, alpha), hs_alpha(bot, alpha));
        if (art_id) hs_slant_image(dl, art_kind, art_id, ImVec2(a.x + bw * 0.42f, a.y), b, k_, hs_alpha(IM_COL32(255, 255, 255, 95), alpha * ease));      /* the picture, faded into the colour */
        {   const ImVec2 q[4] = {ImVec2(a.x + k_, a.y), ImVec2(a.x + bw * 0.62f, a.y), ImVec2(a.x + bw * 0.62f - k_, b.y), ImVec2(a.x, b.y)};      /* the text's side stays readable */
            hs_quad(dl, q, hs_alpha(top, alpha * 0.55f), hs_alpha(bot, alpha * 0.55f)); }
        dl->PushClipRect(a, b, true);                    /* a light sweeping across every few seconds */
        {   float sw = fmodf((float)now * 0.42f, 1.6f) * (bw + bh * 2) - bh;
            hs_slant(dl, ImVec2(a.x + sw, a.y), ImVec2(a.x + sw + bh * 0.5f, b.y), -bh * 0.5f, hs_alpha(IM_COL32(255, 255, 255, 0), alpha), hs_alpha(IM_COL32(255, 255, 255, 60), alpha)); }
        dl->PopClipRect();
        hs_slant(dl, a, ImVec2(b.x, a.y + bh * 0.035f), bh * 0.008f, hs_alpha(edge, alpha), hs_alpha(edge, alpha));
        hs_slant_edge(dl, a, b, k_, hs_alpha(edge, (0.65f + 0.35f * hs_pulse(4)) * alpha), bh * 0.025f);
        float sx = a.x + k_ * 0.55f + bh * 0.20f, sy = a.y + bh * 0.36f;                 /* the star */
        ad_star(dl, ImVec2(sx + bh * 0.02f, sy + bh * 0.03f), bh * 0.19f, hs_alpha(IM_COL32(0, 0, 0, 120), alpha), (float)now * 0.6f);
        ad_star(dl, ImVec2(sx, sy), bh * 0.19f, hs_alpha(edge, alpha), (float)now * 0.6f);
        ad_star(dl, ImVec2(sx, sy), bh * 0.10f, hs_alpha(IM_COL32(255, 255, 255, 200), alpha * (0.5f + 0.5f * hs_pulse(3))), (float)now * 0.6f);
        float tx = sx + bh * 0.30f, tw = b.x - tx - k_ - bh * 0.1f, slide = (1.0f - ease) * bw * 0.08f;
        if (ad.tid) {                                    /* (2026-12-08, owner) a tournament's banner: the owner's logo at the right */
            float lh = bh * 0.60f, lw = hs_logo_w(lh), lx = b.x - k_ * 0.35f - lw - bh * 0.06f;
            if (lw > 0) {
                float bob = sinf((float)now * 2.0f) * bh * 0.012f;
                hs_logo(dl, ImVec2(lx + (1.0f - ease) * bw * 0.05f, a.y + bh * 0.05f + bob), lh, alpha * ease);
                if (lx - tx - bh * 0.08f < tw) tw = lx - tx - bh * 0.08f;
            }
        }
        float ts = bh * 0.30f;
        hs_fit(cut, sizeof cut, F, ts, tw, ad.title);
        while (ts > bh * 0.2f && hs_w(F, ts, ad.title) > tw) { ts -= bh * 0.01f; hs_fit(cut, sizeof cut, F, ts, tw, ad.title); }
        hs_text_outline(dl, F, ts, ImVec2(tx + slide, a.y + bh * 0.06f), hs_alpha(white, alpha * ease), hs_alpha(ring, alpha * ease), cut);
        float ly = a.y + bh * 0.06f + ts * 1.02f;
        if (big[0]) {
            hs_text_outline(dl, F, bh * 0.16f, ImVec2(tx + slide * 1.4f, ly), hs_alpha(edge, alpha * ease), hs_alpha(ring, alpha * ease), big);
            float lx = tx + slide * 1.4f + hs_w(F, bh * 0.16f, big) + bh * 0.25f;
            if (lx + hs_w(f, bh * 0.11f, left) + bh * 0.3f < b.x - k_)
                hs_pill(dl, f, bh * 0.11f, lx + (hs_w(f, bh * 0.11f, left) + bh * 0.13f) * 0.5f, ly + bh * 0.085f, left, hs_alpha(IM_COL32(0, 0, 0, 150), alpha), hs_alpha(white, alpha), 1.0f);
            ly += bh * 0.19f;
        }
        if (ad.sub[0]) { hs_fit(cut, sizeof cut, f, bh * 0.12f, tw, ad.sub); hs_text(dl, f, bh * 0.12f, ImVec2(tx + slide * 1.8f, ly), hs_alpha(white, alpha * ease), cut); ly += bh * 0.15f; }
        float cx = tx, cy = b.y - bh * 0.13f;               /* the chips and what to do, along the bottom */
        for (int i = 0; i < ad.nchips; i++) {
            float pop = (float)((since - 0.4 - i * 0.18) / 0.35); if (pop < 0) pop = 0; if (pop > 1) pop = 1;
            if (pop <= 0) continue;
            float cw = hs_w(F, bh * 0.11f, ad.chips[i]) + bh * 0.13f;
            ImU32 cc = ad_chip_col(ad.chips[i], edge);
            hs_pill(dl, F, bh * 0.11f, cx + cw * 0.5f, cy, ad.chips[i], hs_alpha(IM_COL32(0, 0, 0, 175), alpha), hs_alpha(cc, alpha), pop);
            dl->AddRect(ImVec2(cx, cy - bh * 0.075f), ImVec2(cx + cw, cy + bh * 0.075f), hs_alpha(cc, alpha * pop * 0.8f), bh * 0.075f, 0, bh * 0.012f);
            cx += cw + bh * 0.08f;
        }
        if (ad.tid) {
            const char *act = ad.signed_up ? "YA ESTÁS INSCRITO" : "INSCRÍBETE: ZR > TOURNAMENT";
            float as = bh * 0.11f, aw = hs_w(F, as, act) + as * 1.2f, ax = b.x - k_ * 0.6f - aw * 0.5f - bh * 0.08f;
            if (ax - aw * 0.5f < cx) ax = cx + aw * 0.5f;
            float pulse = ad.signed_up ? 1.0f : 0.75f + 0.25f * hs_pulse(5);
            hs_pill(dl, F, as, ax, cy, act, hs_alpha(ad.signed_up ? IM_COL32(20, 110, 50, 235) : IM_COL32(255, 255, 255, 240), alpha * pulse), hs_alpha(ad.signed_up ? green : ring, alpha), 1.0f);
        }
        if (n > 1) for (int i = 0; i < n; i++)            /* which of several */
            dl->AddCircleFilled(ImVec2(b.x - k_ - bh * 0.1f - (n - 1 - i) * bh * 0.07f, a.y + bh * 0.1f), bh * 0.022f, hs_alpha(i == k ? edge : IM_COL32(255, 255, 255, 90), alpha));
        return;
    }
    /* ---- after a while: a small ribbon at the top right that stays */
    {   float rw = W * 0.30f, rh = H * 0.075f, k_ = rh * 0.3f;
        float x0 = W - rw - W * 0.012f + (1.0f - ease) * rw * 0.15f, y0 = H * 0.012f;
        float pop = since - AD_BIG_S < 0.4 ? (float)((since - AD_BIG_S) / 0.4) : 1.0f;
        ImVec2 a(x0, y0), b(x0 + rw, y0 + rh);
        hs_slant(dl, a, b, k_, hs_alpha(top, pop * 0.96f), hs_alpha(bot, pop * 0.96f));
        if (art_id) hs_slant_image(dl, art_kind, art_id, ImVec2(a.x + rw * 0.55f, a.y), b, k_, hs_alpha(IM_COL32(255, 255, 255, 70), pop));
        hs_slant_edge(dl, a, b, k_, hs_alpha(edge, pop * (0.6f + 0.4f * hs_pulse(3))), rh * 0.04f);
        float lw = ad.tid ? hs_logo_w(rh * 0.86f) : 0;    /* (2026-12-08) a tournament's: the logo instead of the star */
        if (lw > 0) hs_logo(dl, ImVec2(a.x + k_ * 0.5f, a.y + rh * 0.07f), rh * 0.86f, pop);
        else ad_star(dl, ImVec2(a.x + k_ + rh * 0.12f, a.y + rh * 0.5f), rh * 0.26f, hs_alpha(edge, pop), (float)now * 0.6f);
        float tx = lw > 0 ? a.x + k_ * 0.5f + lw + rh * 0.12f : a.x + k_ + rh * 0.48f, tw = b.x - tx - k_;
        hs_fit(cut, sizeof cut, F, rh * 0.34f, tw, ad.title);
        hs_text(dl, F, rh * 0.34f, ImVec2(tx, a.y + rh * 0.08f), hs_alpha(white, pop), cut);
        char l2[160];
        if (ad.tid && ad.signed_up) snprintf(l2, sizeof l2, "%s%sYa estás inscrito", brief, brief[0] ? "  \xC2\xB7  " : "");
        else if (ad.tid) snprintf(l2, sizeof l2, "%s%sInscríbete: ZR > Tournament", brief, brief[0] ? "  \xC2\xB7  " : "");
        else snprintf(l2, sizeof l2, "%s%s%s", brief, brief[0] && ad.sub[0] ? "  \xC2\xB7  " : "", ad.sub);
        hs_fit(cut, sizeof cut, f, rh * 0.26f, tw, l2);
        hs_text(dl, f, rh * 0.26f, ImVec2(tx, a.y + rh * 0.52f), hs_alpha(ad.tid && ad.signed_up ? green : edge, pop), cut);
    }
}
