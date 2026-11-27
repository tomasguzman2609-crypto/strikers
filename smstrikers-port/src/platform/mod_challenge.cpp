// See include/port/mod_challenge.h.

#include "port/mod_challenge.h"
#include "port/host.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

namespace
{

// Re-stat the file at most this often; a spin only needs to land within a fraction of a second,
// and stat'ing a tiny file every single frame is needless I/O.
constexpr int kPollEveryNFrames = 30;

std::string g_path;
std::string g_modsDir;
bool g_havePath = false;
int g_pollCountdown = 0;
int g_activeChallenge = PORT_CHALLENGE_NONE;

// mtime isn't exposed by port_host.h, so change detection is by content instead: cheap enough for
// a one-line file, and it sidesteps filesystems with coarse mtime resolution.
std::string g_lastContent;

PortModChallengeActionFilter g_actionFilter = nullptr;

// The Challenge Super Bowser Cup's curse for the match being played (PORT_CHALLENGE_NONE outside
// one). While set, it stands in for whatever challenge.txt selects.
int g_cupCurse = PORT_CHALLENGE_NONE;
// And whether that match has the cup's "Compañeros únicos rival" switch on.
bool g_cupSidekicksThisMatch = false;

// What PORT_CHALLENGE_ROTATING_CURSE has currently drawn (PORT_CHALLENGE_NONE when it isn't active).
int g_rotatingDraw = PORT_CHALLENGE_NONE;

unsigned int g_matchFrames = 0;

// A private generator, so drawing a challenge doesn't advance the game's own random seed.
unsigned int g_rng = 0;

unsigned int NextRandom()
{
    if (g_rng == 0)
        g_rng = (unsigned int)time(nullptr) | 1u;
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng >> 8;
}

// What actually applies: the cup's curse during a Challenge Super Bowser Cup match, else the file's.
int EffectiveSelected()
{
    return g_cupCurse != PORT_CHALLENGE_NONE ? g_cupCurse : g_activeChallenge;
}

void DrawRotating()
{
    // Any real challenge other than the meta one itself, and not the one just drawn.
    const int first = PORT_CHALLENGE_NONE + 1;
    const int count = PORT_CHALLENGE_COUNT - first;
    int pick;
    do
    {
        pick = first + (int)(NextRandom() % (unsigned int)count);
    } while (pick == PORT_CHALLENGE_ROTATING_CURSE || (pick == g_rotatingDraw && count > 2));
    g_rotatingDraw = pick;
}

// Called whenever the value read from challenge.txt changes.
void SetSelected(int value)
{
    g_activeChallenge = value;
    if (g_cupCurse != PORT_CHALLENGE_NONE)
        return; // the cup's curse rules this match; the file's pick waits for the next one
    if (value == PORT_CHALLENGE_ROTATING_CURSE)
        DrawRotating();
    else
        g_rotatingDraw = PORT_CHALLENGE_NONE;
}

bool ReadFile(std::string& out)
{
    FILE* f = fopen(g_path.c_str(), "rb");
    if (f == nullptr)
        return false;
    char buf[64];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    out.assign(buf);
    return true;
}

void WriteFile(const char* content)
{
    FILE* f = fopen(g_path.c_str(), "wb");
    if (f == nullptr)
        return;
    fputs(content, f);
    fclose(f);
}

int ParseChallenge(const std::string& content)
{
    int value = atoi(content.c_str());
    if (value < PORT_CHALLENGE_NONE || value >= PORT_CHALLENGE_COUNT)
        return PORT_CHALLENGE_NONE;
    return value;
}

} // namespace

static int ReadSkips(void);
extern "C" int PortChallengeCupMixed(void);
extern "C" void PortChallengeCupSetMixed(int on);
static void ReadExtras(void);
static int g_skipsCached = 0;

extern "C" void PortModChallengeInit(void)
{
    char dir[1024];
    if (port_executable_dir(dir, sizeof dir) != 0)
    {
        g_havePath = false;
        return;
    }
    g_modsDir = std::string(dir) + "/mods";
    g_path = g_modsDir + "/challenge.txt";
    g_havePath = true;
    g_pollCountdown = 0;
    g_activeChallenge = PORT_CHALLENGE_NONE;
    g_lastContent.clear();

    std::string content;
    if (ReadFile(content))
    {
        g_lastContent = content;
        SetSelected(ParseChallenge(content));
    }
    g_skipsCached = ReadSkips();
    ReadExtras();

    // Whatever the last run left behind (e.g. a crash mid-match), no match is being played yet.
    PortModChallengeSetMatchPlaying(0);
}

// mods/skips.txt, shared with the companion app (which spends them too): always read-modify-write.
static int ReadSkips(void)
{
    int skips = 0;
    if (FILE* f = fopen((g_modsDir + "/skips.txt").c_str(), "rb"))
    {
        char buf[32];
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[n] = '\0';
        skips = atoi(buf);
        if (skips < 0)
            skips = 0;
    }
    return skips;
}

static void WriteSkips(int skips)
{
    if (FILE* f = fopen((g_modsDir + "/skips.txt").c_str(), "wb"))
    {
        fprintf(f, "%d", skips < 0 ? 0 : skips);
        fclose(f);
    }
}

extern "C" void PortModChallengeAwardSkip(void)
{
    if (!g_havePath)
        return;
    g_skipsCached = ReadSkips() + 1;
    WriteSkips(g_skipsCached);
}

extern "C" void PortModChallengeSetMatchPlaying(int playing)
{
    if (!g_havePath)
        return;
    if (FILE* f = fopen((g_modsDir + "/match_status.txt").c_str(), "wb"))
    {
        fputs(playing ? "1" : "0", f);
        fclose(f);
    }
}

// On unless mods/extras.txt switches it off.
static int g_extraRivalSidekicks = 1;
// Off unless mods/extras.txt switches it on.
static int g_extraMixedSidekicks = 0;

static void WriteExtras(void)
{
    if (!g_havePath)
        return;
    if (FILE* f = fopen((g_modsDir + "/extras.txt").c_str(), "wb"))
    {
        fprintf(f, "rival_sidekicks=%d\nmixed_sidekicks=%d\n", g_extraRivalSidekicks, g_extraMixedSidekicks);
        fclose(f);
    }
}

// mods/extras.txt: "name=value" lines; a missing file or line means the default (rival_sidekicks: on).
static void ReadExtras(void)
{
    int rivalSidekicks = 1;
    int mixedSidekicks = 0;
    if (FILE* f = fopen((g_modsDir + "/extras.txt").c_str(), "rb"))
    {
        char line[128];
        while (fgets(line, sizeof line, f) != nullptr)
        {
            const char* key = "rival_sidekicks=";
            if (strncmp(line, key, strlen(key)) == 0)
                rivalSidekicks = atoi(line + strlen(key)) != 0 ? 1 : 0;
            const char* mixedKey = "mixed_sidekicks=";
            if (strncmp(line, mixedKey, strlen(mixedKey)) == 0)
                mixedSidekicks = atoi(line + strlen(mixedKey)) != 0 ? 1 : 0;
        }
        fclose(f);
    }
    g_extraRivalSidekicks = rivalSidekicks;
    g_extraMixedSidekicks = mixedSidekicks;
}

extern "C" int PortModExtraMixedSidekicks(void)
{
    return g_extraMixedSidekicks;
}

extern "C" int PortModToggleMixedSidekicks(void)
{
    // In a Challenge cup match: the cup's own switch (its next matches).
    if (g_cupCurse != PORT_CHALLENGE_NONE)
    {
        const int on = PortChallengeCupMixed() ? 0 : 1;
        PortChallengeCupSetMixed(on);
        return on;
    }
    g_extraMixedSidekicks = g_extraMixedSidekicks ? 0 : 1;
    WriteExtras();
    return g_extraMixedSidekicks;
}

extern "C" int PortModMixedSidekicksShown(void)
{
    return g_cupCurse != PORT_CHALLENGE_NONE ? PortChallengeCupMixed() : g_extraMixedSidekicks;
}

extern "C" int PortModExtraRivalSidekicks(void)
{
    // A Challenge Super Bowser Cup match follows the cup's own switch (Y in the cup menu); every
    // other match, the general one.
    if (g_cupCurse != PORT_CHALLENGE_NONE)
        return g_cupSidekicksThisMatch ? 1 : 0;
    return g_extraRivalSidekicks ? 1 : 0;
}

extern "C" void PortModChallengeUpdate(void)
{
    if (!g_havePath)
        return;
    if (g_pollCountdown > 0)
    {
        g_pollCountdown--;
        return;
    }
    g_pollCountdown = kPollEveryNFrames;
    ReadExtras();
    g_skipsCached = ReadSkips();

    std::string content;
    if (!ReadFile(content))
        return; // no mods/challenge.txt yet (or it was deleted) - leave the last known state alone
    if (content == g_lastContent)
        return;
    g_lastContent = content;
    SetSelected(ParseChallenge(content));
}

extern "C" int PortModChallengeGetActive(void)
{
    const int selected = EffectiveSelected();
    if (selected == PORT_CHALLENGE_ROTATING_CURSE)
        return g_rotatingDraw;
    return selected;
}

extern "C" int PortModChallengeGetSelected(void)
{
    return EffectiveSelected();
}

extern "C" void PortModChallengeReroll(void)
{
    if (EffectiveSelected() == PORT_CHALLENGE_ROTATING_CURSE)
        DrawRotating();
}

extern "C" const char* PortModChallengeName(int challenge)
{
    // UTF-8, in ID order; must match the companion app's CHALLENGES list.
    static const char* const kNames[PORT_CHALLENGE_COUNT] = {
        "",
        "Solo champinones",
        "Controles invertidos",
        "Sin items",
        "Items infinitos",
        "Velocidad reducida",
        "Velocidad aumentada",
        "Sin centros",
        "Barrida Nerfeada",
        "Sin Tackles",
        "Rival Mas Rapido",
        "Rival con Chomps y Estrellas",
        "Electrocucion Larga",
        "Modo Globito",
        "Shocks Cortos",
        "Gol Doble Rival",
        "Shock Fatal",
        "Capitan Egoista",
        "Ventaja Oponente = Perdiste",
        "Bowser Agresivo",
        "Papa Caliente",
        "Tackles Electricos",
        "Maldicion Rotativa",
        "Estrella Intermitente",
        "Esquive Estelar",
        "Arquero de Papel",
        "Chomp Arbitro",
        "Modo VAR",
        "Arquero Reflectante",
        "Jogo Bonito",
        "Refuerzos",
        "Super Items",
    };
    if (challenge <= PORT_CHALLENGE_NONE || challenge >= PORT_CHALLENGE_COUNT)
        return "";
    return kNames[challenge];
}

extern "C" const char* PortModChallengeDescription(int challenge)
{
    // UTF-8, in ID order: what the challenge does, in a few words, for the on-screen tag.
    static const char* const kDescriptions[PORT_CHALLENGE_COUNT] = {
        "",
        "Tu equipo solo recibe champinones",
        "El stick va al reves",
        "Tu equipo no recibe items",
        "Siempre tienes un item listo",
        "Tus jugadores corren mas lento",
        "Tus jugadores corren mas rapido",
        "No puedes hacer pases elevados",
        "No puedes barrer",
        "No puedes empujar con el hombro",
        "La CPU corre mas rapido",
        "La CPU recibe Chomps y Estrellas mas seguido",
        "La cerca electrica te aturde el doble",
        "Todos tus tiros salen por arriba",
        "La cerca casi no aturde a la CPU",
        "Los goles de la CPU valen doble",
        "Electrocutado por la cerca = fuera del partido",
        "Solo tu capitan puede tirar al arco",
        "Si la CPU se pone adelante, pierdes",
        "Bowser viene mas seguido y cae sobre ti",
        "Mas de 2 s con el balon y explota",
        "Los golpes de la CPU te electrocutan",
        "La maldicion cambia con cada gol",
        "La CPU tiene estrella 1 s cada 7 s",
        "Un esquive exitoso da estrella 1.5 s",
        "Tu arquero se marea con cada tiro",
        "Cada 10 faltas tuyas, un Chomp va por ti",
        "Gol justo despues de una falta tuya: anulado",
        "El arquero rival te devuelve los tiros",
        "Jugadas con estilo llenan la barra; L+R = estrella",
        "Empiezas solo con el capitan; el resto llega despues",
        "La CPU recibe mas items y mas fuertes",
    };
    if (challenge <= PORT_CHALLENGE_NONE || challenge >= PORT_CHALLENGE_COUNT)
        return "";
    return kDescriptions[challenge];
}

static unsigned int g_matchSerial = 0;

extern "C" unsigned int PortModChallengeMatchSerial(void)
{
    return g_matchSerial;
}

extern "C" void PortModChallengeNoteMatchFrame(void)
{
    g_matchFrames++;
}

extern "C" unsigned int PortModChallengeMatchFrameCount(void)
{
    return g_matchFrames;
}

static int g_meterProgress = 0;
static int g_meterTarget = 0;

extern "C" void PortModChallengeSetMeter(int progress, int target)
{
    g_meterProgress = progress;
    g_meterTarget = target;
}

extern "C" void PortModChallengeGetMeter(int* progress, int* target)
{
    *progress = g_meterProgress;
    *target = g_meterTarget;
}

static unsigned int g_varReviews = 0;
static int g_varLastDisallowed = 0;

extern "C" void PortModChallengeVarVerdict(int disallowed)
{
    g_varLastDisallowed = disallowed;
    g_varReviews++;
}

extern "C" unsigned int PortModChallengeVarReviewCount(void)
{
    return g_varReviews;
}

extern "C" int PortModChallengeVarLastDisallowed(void)
{
    return g_varLastDisallowed;
}

extern "C" void PortModChallengeSetActionFilter(PortModChallengeActionFilter filter)
{
    g_actionFilter = filter;
}

extern "C" int PortModChallengeActionBlocked(int padIndex, int action)
{
    if (PortModChallengeGetActive() == PORT_CHALLENGE_NONE || g_actionFilter == nullptr)
        return 0;
    return g_actionFilter(padIndex, action);
}

extern "C" void PortModChallengeClear(void)
{
    g_cupCurse = PORT_CHALLENGE_NONE;
    g_cupSidekicksThisMatch = false;
    g_activeChallenge = PORT_CHALLENGE_NONE;
    g_rotatingDraw = PORT_CHALLENGE_NONE;
    g_lastContent = "0";
    if (g_havePath)
        WriteFile("0");
}

// ---- Challenge Super Bowser Cup ----
//
// mods/challenge_cup.txt remembers, across sessions, whether the Super Bowser Cup in progress is the
// challenge kind, which curse the current round drew (so quitting and replaying a match can't
// re-roll it), the curse lined up for the next match, the last curse played, how often each curse
// has come up this cup, and the cup's "Compañeros únicos rival" switch:
//   active=0/1, round=<key>, curse=<id>, pending=<id>, last=<id>, sidekicks=0/1, used<id>=<count>
// The companion app reads it too, and may rewrite pending= between matches to spend a roulette
// skip, so the game re-reads it before every use rather than keeping its own copy.

namespace
{

// The curses this cup draws from: every challenge except 1, 2, 8, 11, 12, 14 and 19 (the companion
// app's skip keeps its own copy of this list).
const int kCupPool[] = { 3, 4, 5, 6, 7, 9, 10, 13, 15, 16, 17, 18, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
constexpr int kCupPoolSize = (int)(sizeof kCupPool / sizeof kCupPool[0]);

struct CupState
{
    int active = 0;
    int round = -1000000;
    int curse = PORT_CHALLENGE_NONE;
    int pending = PORT_CHALLENGE_NONE;
    int last = PORT_CHALLENGE_NONE;
    int sidekicks = 0;
    int mixed = 0; // the cup's own "Companeros mezclados" switch
    int used[PORT_CHALLENGE_COUNT] = {};
    // The cup's matches so far, for the cup hub's ticker: the round, its curse and the score (the
    // human side's goals first). `finished` keeps them shown once the cup is over.
    struct Result
    {
        int round, curse, mine, theirs;
    };
    static constexpr int kMaxResults = 16;
    Result results[kMaxResults] = {};
    int resultCount = 0;
    int finished = 0;
};

CupState g_cup;

bool InCupPool(int id)
{
    for (int i = 0; i < kCupPoolSize; i++)
        if (kCupPool[i] == id)
            return true;
    return false;
}

std::string CupPath()
{
    return g_modsDir + "/challenge_cup.txt";
}

void LoadCup()
{
    if (!g_havePath)
        return;
    FILE* f = fopen(CupPath().c_str(), "rb");
    if (f == nullptr)
        return; // keep what is in memory
    g_cup = CupState();
    char line[64];
    while (fgets(line, sizeof line, f) != nullptr)
    {
        int id, value;
        if (sscanf(line, "used%d=%d", &id, &value) == 2)
        {
            if (id > PORT_CHALLENGE_NONE && id < PORT_CHALLENGE_COUNT && value >= 0)
                g_cup.used[id] = value;
        }
        else if (sscanf(line, "active=%d", &value) == 1)
            g_cup.active = value != 0 ? 1 : 0;
        else if (sscanf(line, "round=%d", &value) == 1)
            g_cup.round = value;
        else if (sscanf(line, "curse=%d", &value) == 1)
            g_cup.curse = value;
        else if (sscanf(line, "pending=%d", &value) == 1)
            g_cup.pending = value;
        else if (sscanf(line, "last=%d", &value) == 1)
            g_cup.last = value;
        else if (sscanf(line, "sidekicks=%d", &value) == 1)
            g_cup.sidekicks = value != 0 ? 1 : 0;
        else if (sscanf(line, "mixed=%d", &value) == 1)
            g_cup.mixed = value != 0 ? 1 : 0;
        else if (sscanf(line, "finished=%d", &value) == 1)
            g_cup.finished = value != 0 ? 1 : 0;
        else
        {
            CupState::Result r;
            if (sscanf(line, "result=%d,%d,%d,%d", &r.round, &r.curse, &r.mine, &r.theirs) == 4
                && g_cup.resultCount < CupState::kMaxResults)
                g_cup.results[g_cup.resultCount++] = r;
        }
    }
    fclose(f);
}

void SaveCup()
{
    if (!g_havePath)
        return;
    FILE* f = fopen(CupPath().c_str(), "wb");
    if (f == nullptr)
        return;
    fprintf(f, "active=%d\nround=%d\ncurse=%d\npending=%d\nlast=%d\nsidekicks=%d\n", g_cup.active, g_cup.round,
            g_cup.curse, g_cup.pending, g_cup.last, g_cup.sidekicks);
    for (int id = PORT_CHALLENGE_NONE + 1; id < PORT_CHALLENGE_COUNT; id++)
        if (g_cup.used[id] > 0)
            fprintf(f, "used%d=%d\n", id, g_cup.used[id]);
    fprintf(f, "finished=%d\nmixed=%d\n", g_cup.finished, g_cup.mixed);
    for (int i = 0; i < g_cup.resultCount; i++)
        fprintf(f, "result=%d,%d,%d,%d\n", g_cup.results[i].round, g_cup.results[i].curse, g_cup.results[i].mine,
                g_cup.results[i].theirs);
    fclose(f);
}

// Never `exclude` (the curse the next match would follow); otherwise every curse can come up, but
// each time one does its chance halves for the rest of the cup.
int DrawCupCurse(int exclude)
{
    double weights[kCupPoolSize];
    double total = 0.0;
    for (int i = 0; i < kCupPoolSize; i++)
    {
        const int id = kCupPool[i];
        const int uses = g_cup.used[id] < 30 ? g_cup.used[id] : 30;
        weights[i] = id == exclude ? 0.0 : 1.0 / (double)(1u << uses);
        total += weights[i];
    }
    double roll = (double)(NextRandom() & 0xFFFFFF) / (double)0x1000000 * total;
    for (int i = 0; i < kCupPoolSize; i++)
    {
        if (weights[i] <= 0.0)
            continue;
        if (roll < weights[i])
            return kCupPool[i];
        roll -= weights[i];
    }
    for (int i = kCupPoolSize - 1; i >= 0; i--)
        if (weights[i] > 0.0)
            return kCupPool[i];
    return kCupPool[0];
}

} // namespace

extern "C" int PortChallengeCupIsActive(void)
{
    LoadCup();
    return g_cup.active;
}

extern "C" void PortChallengeCupStart(int challenge)
{
    LoadCup();
    const int sidekicks = g_cup.sidekicks;
    const int mixed = g_cup.mixed;
    g_cup = CupState();
    g_cup.sidekicks = sidekicks;
    g_cup.mixed = mixed;
    g_cup.active = challenge != 0 ? 1 : 0;
    // The first match's curse is drawn up front, so the companion app can show it (and skip it).
    if (g_cup.active)
        g_cup.pending = DrawCupCurse(PORT_CHALLENGE_NONE);
    SaveCup();
}

extern "C" void PortChallengeCupEnd(void)
{
    LoadCup();
    if (!g_cup.active)
        return;
    g_cup.active = 0;
    g_cup.finished = 1;
    g_cup.pending = PORT_CHALLENGE_NONE;
    SaveCup();
}

extern "C" void PortChallengeCupRecordResult(int mine, int theirs)
{
    if (g_cupCurse == PORT_CHALLENGE_NONE)
        return; // not a Challenge cup match
    // (The cup may already be marked over: the final's result can close the knockout before the
    // match reaches GS_END_GAME.)
    LoadCup();
    // The round's result, replacing an earlier one for the same round (a replayed match).
    int slot = -1;
    for (int i = 0; i < g_cup.resultCount; i++)
        if (g_cup.results[i].round == g_cup.round)
            slot = i;
    if (slot < 0)
    {
        if (g_cup.resultCount >= CupState::kMaxResults)
            return;
        slot = g_cup.resultCount++;
    }
    g_cup.results[slot] = { g_cup.round, g_cupCurse, mine, theirs };
    SaveCup();
}

extern "C" int PortChallengeCupHasResults(void)
{
    LoadCup();
    return ((g_cup.active || g_cup.finished) && g_cup.resultCount > 0) ? 1 : 0;
}

extern "C" int PortChallengeCupFinished(void)
{
    LoadCup();
    return g_cup.finished;
}

extern "C" int PortChallengeCupSummary(char* buf, int size, int* pWins)
{
    LoadCup();
    int wins = 0;
    std::string entries[CupState::kMaxResults];
    for (int i = 0; i < g_cup.resultCount; i++)
    {
        const CupState::Result& r = g_cup.results[i];
        if (r.mine > r.theirs)
            wins++;
        char entry[96];
        snprintf(entry, sizeof entry, "%s %d-%d", PortModChallengeName(r.curse), r.mine, r.theirs);
        entries[i] = entry;
    }
    if (pWins != nullptr)
        *pWins = wins;
    if (buf != nullptr && size > 0)
    {
        // As many of the latest matches as fit in `size`, and "..." before them if the earlier
        // ones don't (the ticker can only show so much).
        static const char kSep[] = "   -   ";
        static const char kMore[] = "...   ";
        const size_t room = (size_t)size - 1;
        std::string text;
        int first = g_cup.resultCount;
        while (first > 0)
        {
            std::string candidate = entries[first - 1] + (text.empty() ? "" : kSep) + text;
            const size_t need = candidate.size() + (first - 1 > 0 ? sizeof(kMore) - 1 : 0);
            if (need > room && !text.empty())
                break;
            text = candidate;
            first--;
        }
        if (first > 0)
            text = kMore + text;
        if (text.size() > room)
            text.resize(room);
        memcpy(buf, text.c_str(), text.size() + 1);
    }
    return g_cup.resultCount;
}

extern "C" void PortChallengeCupBeginMatch(int inSuperBowserCup, int roundKey)
{
    LoadCup();
    g_matchSerial++;
    g_cupCurse = PORT_CHALLENGE_NONE;
    g_cupSidekicksThisMatch = false;
    if (inSuperBowserCup && g_cup.active)
    {
        if (roundKey != g_cup.round || !InCupPool(g_cup.curse))
        {
            g_cup.curse = InCupPool(g_cup.pending) && g_cup.pending != g_cup.last ? g_cup.pending
                                                                                  : DrawCupCurse(g_cup.last);
            g_cup.round = roundKey;
            g_cup.last = g_cup.curse;
            g_cup.used[g_cup.curse]++;
            // Line up the next match's curse now, so it can be seen (and skipped) between matches.
            g_cup.pending = DrawCupCurse(g_cup.curse);
            SaveCup();
        }
        g_cupCurse = g_cup.curse;
        g_cupSidekicksThisMatch = g_cup.sidekicks != 0;
    }
    // The rotating draw follows whichever selection now applies.
    if (EffectiveSelected() == PORT_CHALLENGE_ROTATING_CURSE)
    {
        if (g_rotatingDraw == PORT_CHALLENGE_NONE)
            DrawRotating();
    }
    else
        g_rotatingDraw = PORT_CHALLENGE_NONE;
}

extern "C" int PortChallengeCupCurse(void)
{
    return g_cupCurse;
}

extern "C" int PortChallengeCupSidekicks(void)
{
    LoadCup();
    return g_cup.sidekicks;
}

extern "C" void PortChallengeCupSetSidekicks(int on)
{
    LoadCup();
    g_cup.sidekicks = on != 0 ? 1 : 0;
    SaveCup();
}

// ---- Spending a skip in the game ----

static bool g_skipWindowOpen = false;
static unsigned int g_skipSerial = 0;

extern "C" int PortModChallengeSkips(void)
{
    return g_skipsCached;
}

extern "C" void PortModChallengeSetSkipWindow(int open)
{
    g_skipWindowOpen = open != 0;
}

extern "C" int PortModChallengeSkipWindowOpen(void)
{
    return (g_skipWindowOpen && g_skipsCached > 0 && PortModChallengeGetActive() != PORT_CHALLENGE_NONE) ? 1 : 0;
}

extern "C" unsigned int PortModChallengeSkipSerial(void)
{
    return g_skipSerial;
}

extern "C" int PortModChallengeUseSkip(void)
{
    if (!g_havePath || !PortModChallengeSkipWindowOpen())
        return 0;
    const int skips = ReadSkips();
    if (skips <= 0)
    {
        g_skipsCached = 0;
        return 0;
    }

    if (g_cupCurse != PORT_CHALLENGE_NONE)
    {
        // A Challenge cup match: another curse for this round, under the cup's own rules (never the
        // one being skipped, and the chance of those already seen kept low).
        LoadCup();
        const int next = DrawCupCurse(g_cup.curse);
        g_cup.curse = next;
        g_cup.last = next;
        g_cup.used[next]++;
        if (g_cup.pending == next)
            g_cup.pending = DrawCupCurse(next);
        SaveCup();
        g_cupCurse = next;
        g_rotatingDraw = PORT_CHALLENGE_NONE;
        if (next == PORT_CHALLENGE_ROTATING_CURSE)
            DrawRotating();
    }
    else if (g_activeChallenge == PORT_CHALLENGE_ROTATING_CURSE)
    {
        // Maldición Rotativa: a new draw, the way a goal makes one.
        DrawRotating();
    }
    else
    {
        // The roulette's challenge: like the companion app's skip, any other challenge. Written to
        // challenge.txt so the file stays the truth about what is being played.
        const int current = g_activeChallenge;
        const int first = PORT_CHALLENGE_NONE + 1;
        const int count = PORT_CHALLENGE_COUNT - first;
        int next;
        do
        {
            next = first + (int)(NextRandom() % (unsigned int)count);
        } while (next == current && count > 1);
        char content[16];
        snprintf(content, sizeof content, "%d", next);
        WriteFile(content);
        g_lastContent = content;
        SetSelected(next);
    }

    g_skipsCached = skips - 1;
    WriteSkips(g_skipsCached);
    g_skipSerial++;
    return 1;
}

// ---- The rival sidekick buffs' switch, from the pause menu ----

extern "C" int PortModRivalSidekicksInCup(void)
{
    return g_cupCurse != PORT_CHALLENGE_NONE ? 1 : 0;
}

extern "C" int PortModToggleRivalSidekicks(void)
{
    if (g_cupCurse != PORT_CHALLENGE_NONE)
    {
        // A Challenge cup match: the cup's own switch, for this match and the rest of the cup.
        const int on = g_cupSidekicksThisMatch ? 0 : 1;
        PortChallengeCupSetSidekicks(on);
        g_cupSidekicksThisMatch = on != 0;
        return on;
    }
    // Any other match: the general switch, kept in mods/extras.txt for the next ones too.
    g_extraRivalSidekicks = g_extraRivalSidekicks ? 0 : 1;
    WriteExtras();
    return g_extraRivalSidekicks;
}

extern "C" int PortChallengeCupMixed(void)
{
    LoadCup();
    return g_cup.mixed;
}

extern "C" void PortChallengeCupSetMixed(int on)
{
    LoadCup();
    g_cup.mixed = on != 0 ? 1 : 0;
    SaveCup();
}
