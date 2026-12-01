#include <wups.h>
#include <coreinit/title.h>
#include <coreinit/time.h>
#include <coreinit/memorymap.h>
#include <vpad/input.h>
#include <function_patcher/function_patching.h>
#include <notifications/notifications.h>
#include <cstdlib>
#include <cstdint>

WUPS_PLUGIN_NAME("Splatoon1 PM Emote");
WUPS_PLUGIN_DESCRIPTION("Private match random emote on other player Nice");
WUPS_PLUGIN_VERSION("v1.1");
WUPS_PLUGIN_AUTHOR("CustomDev");
WUPS_PLUGIN_LICENSE("GPL");

WUPS_USE_WUT_DEVOPTAB();

// ===== ここを実アドレスに設定(0のままだと安全に無効化されます) =====
constexpr uint32_t ADDR_GAME_MODE       = 0;
constexpr uint32_t MODE_PRIVATE_MATCH   = 0x04;
constexpr uint32_t ADDR_ON_PLAYER_NICE  = 0;
constexpr uint32_t ADDR_PLAY_EMOTE_FUNC = 0;
constexpr uint32_t ADDR_LOCAL_PLAYER    = 0;
// ====================================================================

constexpr uint64_t TID_US = 0x0005000010176900ULL;
constexpr uint64_t TID_EU = 0x0005000010176A00ULL;
constexpr uint64_t TID_JP = 0x0005000010162B00ULL;

constexpr uint32_t ALL_EMOTE_IDS[] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
    0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D
};
constexpr size_t EMOTE_COUNT = sizeof(ALL_EMOTE_IDS) / sizeof(ALL_EMOTE_IDS[0]);

constexpr uint32_t EMOTE_COOLDOWN_MS = 1500;

static volatile bool gIsSplatoon1    = false;
static volatile bool gAddrOk         = false;
static volatile bool gPendingEmote   = false;
static bool gMenuOpen                = false;
static bool gRandomEmoteOn           = false;
static bool gNotifOk                 = false;
static OSTime gLastEmoteTime         = 0;
static PatchedFunctionHandle gNiceHandle = 0;

static void Notify(const char *msg) {
    if (gNotifOk) NotificationModule_AddInfoNotification(msg);
}

static bool AddrsConfigured() {
    return ADDR_GAME_MODE && ADDR_ON_PLAYER_NICE && ADDR_PLAY_EMOTE_FUNC && ADDR_LOCAL_PLAYER &&
           OSIsAddressValid(ADDR_GAME_MODE) && OSIsAddressValid(ADDR_ON_PLAYER_NICE) &&
           OSIsAddressValid(ADDR_PLAY_EMOTE_FUNC) && OSIsAddressValid(ADDR_LOCAL_PLAYER);
}

static bool IsPrivateMatch() {
    if (!gIsSplatoon1 || !gAddrOk) return false;
    auto pMode = reinterpret_cast<volatile uint32_t *>(ADDR_GAME_MODE);
    return *pMode == MODE_PRIVATE_MATCH;
}

typedef void (*PlayEmoteFn)(void *playerObj, uint32_t emoteId);

static void PlayRandomEmoteOnce() {
    auto pPlayerPtr = reinterpret_cast<volatile uint32_t *>(ADDR_LOCAL_PLAYER);
    uint32_t playerAddr = *pPlayerPtr;
    if (playerAddr == 0 || !OSIsAddressValid(playerAddr)) return;

    uint32_t emoteId = ALL_EMOTE_IDS[std::rand() % EMOTE_COUNT];
    auto fn = reinterpret_cast<PlayEmoteFn>(ADDR_PLAY_EMOTE_FUNC);
    fn(reinterpret_cast<void *>(playerAddr), emoteId);
}

DECL_FUNCTION(void, OnPlayerNiceHook, void *playerObj, uint8_t signalType, bool isRemotePlayer) {
    real_OnPlayerNiceHook(playerObj, signalType, isRemotePlayer);

    if (gRandomEmoteOn && isRemotePlayer && signalType == 0 && IsPrivateMatch()) {
        gPendingEmote = true;
    }
}

DECL_FUNCTION(int32_t, VPADRead, VPADChan chan, VPADStatus *buffers, uint32_t count, VPADReadError *error) {
    VPADReadError realError = VPAD_READ_SUCCESS;
    int32_t result = real_VPADRead(chan, buffers, count, &realError);
    if (error) *error = realError;

    if (chan != VPAD_CHAN_0 || buffers == nullptr || result <= 0 || realError != VPAD_READ_SUCCESS) {
        return result;
    }

    if (!IsPrivateMatch()) {
        gMenuOpen      = false;
        gRandomEmoteOn = false;
        gPendingEmote  = false;
        return result;
    }

    uint32_t trigger = buffers[0].trigger;

    if (trigger & VPAD_BUTTON_STICK_L) {
        gMenuOpen = !gMenuOpen;
        Notify(gMenuOpen ? "Menu Open (A: Emote Toggle)" : "Menu Closed");
    }

    if (gMenuOpen) {
        for (int32_t i = 0; i < result; i++) {
            buffers[i].trigger &= ~(VPAD_BUTTON_A | VPAD_BUTTON_B);
            buffers[i].hold    &= ~(VPAD_BUTTON_A | VPAD_BUTTON_B);
            buffers[i].release &= ~(VPAD_BUTTON_A | VPAD_BUTTON_B);
        }
        if (trigger & VPAD_BUTTON_A) {
            gRandomEmoteOn = !gRandomEmoteOn;
            gPendingEmote  = false;
            Notify(gRandomEmoteOn ? "Emote: ON" : "Emote: OFF");
        }
        if (trigger & VPAD_BUTTON_B) {
            gMenuOpen = false;
            Notify("Menu Closed");
        }
    }

    if (gPendingEmote) {
        gPendingEmote = false;
        OSTime now = OSGetTime();
        if (gRandomEmoteOn && OSTicksToMilliseconds(now - gLastEmoteTime) >= EMOTE_COOLDOWN_MS) {
            gLastEmoteTime = now;
            PlayRandomEmoteOnce();
        }
    }

    return result;
}

WUPS_MUST_REPLACE_FOR_PROCESS(VPADRead, WUPS_LOADER_LIBRARY_VPAD, VPADRead, WUPS_FP_TARGET_PROCESS_GAME);

static void RemoveNicePatch() {
    if (gNiceHandle) {
        FunctionPatcher_RemoveFunctionPatch(gNiceHandle);
        gNiceHandle = 0;
    }
}

INITIALIZE_PLUGIN() {
    gNotifOk = (NotificationModule_InitLibrary() == NOTIFICATION_MODULE_RESULT_SUCCESS);
    FunctionPatcher_InitLibrary();
    std::srand((unsigned) OSGetTick());
}

DEINITIALIZE_PLUGIN() {
    RemoveNicePatch();
    FunctionPatcher_DeInitLibrary();
    NotificationModule_DeInitLibrary();
    gNotifOk = false;
}

ON_APPLICATION_START() {
    RemoveNicePatch();
    uint64_t titleId = OSGetTitleID();
    gIsSplatoon1   = (titleId == TID_US || titleId == TID_EU || titleId == TID_JP);
    gMenuOpen      = false;
    gRandomEmoteOn = false;
    gPendingEmote  = false;
    gAddrOk        = false;
    gLastEmoteTime = 0;

    if (!gIsSplatoon1) return;

    if (!AddrsConfigured()) {
        if (gNotifOk) NotificationModule_AddErrorNotification("Splatoon PM Emote: addresses not set");
        return;
    }

    function_replacement_data_t repl = REPLACE_FUNCTION_VIA_ADDRESS_FOR_PROCESS(
        OnPlayerNiceHook, OSEffectiveToPhysical(ADDR_ON_PLAYER_NICE), ADDR_ON_PLAYER_NICE,
        FP_TARGET_PROCESS_GAME_AND_MENU);
    bool patched = false;
    if (FunctionPatcher_AddFunctionPatch(&repl, &gNiceHandle, &patched) == FUNCTION_PATCHER_RESULT_SUCCESS && patched) {
        gAddrOk = true;
    } else if (gNotifOk) {
        NotificationModule_AddErrorNotification("Splatoon PM Emote: patch failed");
    }
}

ON_APPLICATION_ENDS() {
    gAddrOk        = false;
    gPendingEmote  = false;
    gIsSplatoon1   = false;
    gMenuOpen      = false;
    gRandomEmoteOn = false;
    RemoveNicePatch();
}
