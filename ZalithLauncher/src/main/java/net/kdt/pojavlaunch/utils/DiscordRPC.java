package net.kdt.pojavlaunch.utils;

import android.app.Activity;
import android.util.Log;

import com.movtery.zalithlauncher.setting.AllSettings;

import net.kdt.pojavlaunch.discord.DiscordSdkBridge;

import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/**
 * Best-effort Discord Rich Presence facade over {@link DiscordSdkBridge}.
 *
 * Uses Discord's official Social SDK bound RPC service through the installed
 * Discord Android app (no user tokens required). Every entry point swallows
 * failures so devices without Discord still launch Minecraft normally.
 */
public final class DiscordRPC {

    private static final String TAG = "DiscordRPC";

    public static final String APP_NAME = "Zalith Launcher";

    private static volatile boolean sInitialized = false;
    private static volatile long sActiveAppId = 0L;
    private static volatile String sDetails;
    private static volatile String sState;
    private static volatile String sLargeImageText;
    private static volatile long sStartTimestampMs;

    private static ScheduledExecutorService sPresenceTicker;

    private DiscordRPC() {}

    public static boolean isEnabled() {
        try {
            return AllSettings.getDiscordRpcEnabled().getValue();
        } catch (Throwable t) {
            return false;
        }
    }

    public static long getConfiguredAppId() {
        try {
            String raw = AllSettings.getDiscordAppId().getValue();
            if (raw == null) return 0L;
            String trimmed = raw.trim();
            if (trimmed.isEmpty() || !trimmed.matches("\\d{10,25}")) return 0L;
            return Long.parseLong(trimmed);
        } catch (Throwable t) {
            return 0L;
        }
    }

    public static synchronized boolean init(Activity activity) {
        if (activity == null) return false;
        if (!isEnabled()) return false;

        long appId = getConfiguredAppId();
        if (appId == 0L) {
            return false;
        }

        if (sInitialized && sActiveAppId == appId && DiscordSdkBridge.isInitialized()) {
            return true;
        }

        if (sActiveAppId != 0L && sActiveAppId != appId) {
            clear();
        }

        if (!DiscordSdkBridge.isLibraryLoaded()) {
            Log.i(TAG, "Discord native libraries unavailable; skipping RPC");
            return false;
        }
        if (!DiscordSdkBridge.isDiscordAppInstalled(activity)) {
            Log.i(TAG, "Discord Android app not installed; skipping RPC");
            return false;
        }

        try {
            sInitialized = DiscordSdkBridge.initialize(activity, appId);
            sActiveAppId = sInitialized ? appId : 0L;
            return sInitialized;
        } catch (Throwable t) {
            Log.w(TAG, "Discord RPC init failed", t);
            sInitialized = false;
            sActiveAppId = 0L;
            return false;
        }
    }

    public static void updateLauncherPresence(Activity activity) {
        if (!isEnabled() || getConfiguredAppId() == 0L) {
            clear();
            return;
        }
        updatePresence(activity, "In Launcher", "Browsing profiles", APP_NAME);
    }

    public static void updateGamePresence(Activity activity, String versionName) {
        if (!isEnabled() || getConfiguredAppId() == 0L) {
            clear();
            return;
        }
        String label = versionLabel(versionName);
        String details = "Minecraft " + label;
        String state = (versionName != null && !versionName.trim().isEmpty())
                ? versionName.trim()
                : "Playing";
        updatePresence(activity, details, state, "Minecraft " + label);
    }

    public static void updatePresence(Activity activity, String details, String state, String largeImageText) {
        if (!isEnabled() || getConfiguredAppId() == 0L) {
            clear();
            return;
        }
        sDetails = details;
        sState = state;
        sLargeImageText = largeImageText;
        if (sStartTimestampMs == 0L) {
            sStartTimestampMs = System.currentTimeMillis();
        }
        if (!sInitialized || !DiscordSdkBridge.isInitialized()) {
            init(activity);
        }
        if (!sInitialized || !DiscordSdkBridge.isInitialized()) return;
        startTicker();
        pushLatest();
    }

    public static String versionLabel(String versionName) {
        if (versionName == null) return "Java Edition";
        String id = versionName.trim();
        if (id.isEmpty()) return "Java Edition";
        for (String part : id.split("[-_+ ]")) {
            if (part.matches("\\d+\\.\\d+(\\.\\d+)?")
                    && (part.startsWith("1.") || part.startsWith("2."))) {
                return part;
            }
        }
        return id;
    }

    private static synchronized void startTicker() {
        if (sPresenceTicker != null && !sPresenceTicker.isShutdown()) return;
        sPresenceTicker = Executors.newSingleThreadScheduledExecutor(r -> {
            Thread t = new Thread(r, "DiscordRPC-Presence");
            t.setDaemon(true);
            return t;
        });
        sPresenceTicker.scheduleWithFixedDelay(DiscordRPC::pushLatest, 0, 60, TimeUnit.SECONDS);
        sPresenceTicker.schedule(DiscordRPC::pushLatest, 1500, TimeUnit.MILLISECONDS);
        sPresenceTicker.schedule(DiscordRPC::pushLatest, 4000, TimeUnit.MILLISECONDS);
    }

    private static void pushLatest() {
        if (!sInitialized || !DiscordSdkBridge.isInitialized()) return;
        try {
            DiscordSdkBridge.updateRichPresence(
                    APP_NAME,
                    sDetails,
                    sState,
                    null, sLargeImageText,
                    null, null,
                    sStartTimestampMs,
                    DiscordSdkBridge.DISPLAY_NAME,
                    null, null,
                    null, null,
                    null, null
            );
        } catch (Throwable t) {
            Log.w(TAG, "Discord presence update failed", t);
        }
    }

    public static void clear() {
        boolean wasInitialized = sInitialized;
        synchronized (DiscordRPC.class) {
            if (sPresenceTicker != null) {
                sPresenceTicker.shutdownNow();
                sPresenceTicker = null;
            }
        }
        sInitialized = false;
        sActiveAppId = 0L;
        sDetails = null;
        sState = null;
        sLargeImageText = null;
        sStartTimestampMs = 0L;
        if (!wasInitialized) {
            return;
        }
        try {
            DiscordSdkBridge.clearRichPresence();
        } catch (Throwable ignored) {}
        try {
            DiscordSdkBridge.shutdown();
        } catch (Throwable ignored) {}
    }
}
