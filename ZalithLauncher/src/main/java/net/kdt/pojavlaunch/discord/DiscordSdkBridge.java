package net.kdt.pojavlaunch.discord;

import android.content.Context;
import android.util.Log;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/**
 * JNI bridge to the Discord Social SDK client shipped as
 * {@code libdiscord_bridge.so} / {@code libdiscord_partner_sdk.so}.
 *
 * <p>The class name and the native method names below must stay in sync with the
 * exported symbols in the libraries:
 * {@code Java_net_kdt_pojavlaunch_discord_DiscordSdkBridge_*}. Renaming either side
 * causes {@link UnsatisfiedLinkError} at runtime.</p>
 *
 * <p>This deliberately exposes only the methods that the bundled bridge exports for
 * the {@code net.kdt.pojavlaunch} namespace. All entry points fail soft so a device
 * without the Discord app (or without one of the libraries) can still launch the game.</p>
 */
public final class DiscordSdkBridge {

    private static final String TAG = "DiscordSdkBridge";

    private static volatile boolean sLibraryLoaded = false;
    private static volatile boolean sSdkInitialized = false;
    private static ScheduledExecutorService sCallbackTicker;

    /** Friends-list text after "Playing": the application name */
    public static final int DISPLAY_NAME = 0;
    /** Friends-list text after "Playing": the state line */
    public static final int DISPLAY_STATE = 1;
    /** Friends-list text after "Playing": the details line */
    public static final int DISPLAY_DETAILS = 2;

    static {
        try {
            // Order matters: the bridge has a DT_NEEDED entry on the partner SDK.
            System.loadLibrary("discord_partner_sdk");
            System.loadLibrary("discord_bridge");
            sLibraryLoaded = true;
            Log.i(TAG, "Discord Social SDK native libraries loaded");
        } catch (Throwable t) {
            sLibraryLoaded = false;
            Log.w(TAG, "Could not load Discord Social SDK native libraries", t);
        }
    }

    private DiscordSdkBridge() {}

    public static boolean isLibraryLoaded() {
        return sLibraryLoaded;
    }

    public static boolean isInitialized() {
        return sSdkInitialized;
    }

    /**
     * Initializes the native client. The Discord SDK needs an engine {@link android.app.Activity}
     * so its RPC client can resolve intents against the installed Discord app.
     */
    public static synchronized boolean initialize(@NonNull Context context, long applicationId) {
        if (!sLibraryLoaded) {
            Log.w(TAG, "Native library not loaded; skipping Discord SDK init");
            return false;
        }
        if (sSdkInitialized) {
            return true;
        }

        try {
            android.app.Activity engineAct = null;
            try {
                engineAct = com.discord.socialsdk.DiscordSocialSdkInit.getEngineActivity();
            } catch (Throwable ignored) {}

            if (engineAct == null && context instanceof android.app.Activity) {
                try {
                    com.discord.socialsdk.DiscordSocialSdkInit.setEngineActivity((android.app.Activity) context);
                } catch (Throwable t) {
                    Log.w(TAG, "setEngineActivity failed", t);
                }
                try {
                    // Re-read even after a failure: the SDK stores the Activity before
                    // initializing the WebRTC / partner contexts.
                    engineAct = com.discord.socialsdk.DiscordSocialSdkInit.getEngineActivity();
                } catch (Throwable ignored) {}
            }

            if (engineAct == null) {
                Log.w(TAG, "DiscordSocialSdkInit has no engine Activity yet; deferring init");
                return false;
            }

            boolean ok = nativeInit(applicationId);
            sSdkInitialized = ok;
            if (ok) {
                Log.i(TAG, "Discord Social SDK client initialized for ID " + applicationId);
                startCallbackTicker();
            }
            return ok;
        } catch (Throwable t) {
            Log.e(TAG, "Error initializing Discord Social SDK native client", t);
            return false;
        }
    }

    private static synchronized void startCallbackTicker() {
        if (sCallbackTicker != null && !sCallbackTicker.isShutdown()) return;
        sCallbackTicker = Executors.newSingleThreadScheduledExecutor(r -> {
            Thread t = new Thread(r, "DiscordSdk-Callbacks");
            t.setDaemon(true);
            return t;
        });
        sCallbackTicker.scheduleWithFixedDelay(DiscordSdkBridge::runCallbacks,
                50, 100, TimeUnit.MILLISECONDS);
    }

    public static void runCallbacks() {
        if (!sSdkInitialized) return;
        try {
            nativeRunCallbacks();
        } catch (Throwable ignored) {}
    }

    /**
     * Clears the presence and drops the native client so another process can own the
     * single RPC connection to the Discord app. {@link #initialize} may be called again.
     */
    public static synchronized void shutdown() {
        if (sCallbackTicker != null) {
            sCallbackTicker.shutdownNow();
            try {
                sCallbackTicker.awaitTermination(400, TimeUnit.MILLISECONDS);
            } catch (InterruptedException ignored) {}
            sCallbackTicker = null;
        }
        if (sSdkInitialized) {
            try {
                nativeShutdown();
            } catch (Throwable ignored) {}
            sSdkInitialized = false;
        }
    }

    /**
     * Pushes a full activity to the Discord app. The leading {@code name} is the
     * "Playing &lt;name&gt;" line; the next six strings follow Discord's C++ activity
     * blueprint exactly: {@code details}, {@code state}, {@code largeImage},
     * {@code largeText}, {@code smallImage}, {@code smallText}.
     *
     * <p>{@code statusDisplayType} is <b>not</b> {@code ActivityType}. The native
     * bridge always sets {@code Discord_ActivityTypes_Playing} (0); this integer
     * selects which line is shown after "Playing" (0 = name, 1 = state,
     * 2 = details).</p>
     *
     * <p>Images are public https URLs (Discord proxies them), buttons are optional
     * (both label and url needed), {@code detailsUrl} makes the details line
     * clickable and {@code largeUrl} makes the big image clickable.</p>
     */
    public static boolean updateRichPresence(
            @Nullable String name,
            @Nullable String details,
            @Nullable String state,
            @Nullable String largeImage,
            @Nullable String largeText,
            @Nullable String smallImage,
            @Nullable String smallText,
            long startTimestampMs,
            int statusDisplayType,
            @Nullable String largeUrl,
            @Nullable String detailsUrl,
            @Nullable String button1Label, @Nullable String button1Url,
            @Nullable String button2Label, @Nullable String button2Url) {
        if (!sSdkInitialized) return false;
        try {
            // Strict JNI order: name, details, state, largeImage, largeText,
            // smallImage, smallText, startTimestampMs, statusDisplayType, ...
            return nativeUpdateRichPresence(name, details, state, largeImage, largeText,
                    smallImage, smallText, startTimestampMs, statusDisplayType,
                    largeUrl, detailsUrl,
                    button1Label, button1Url, button2Label, button2Url);
        } catch (Throwable t) {
            Log.w(TAG, "Error in nativeUpdateRichPresence", t);
            return false;
        }
    }

    /** Whether the Discord Android app (the RPC transport) is installed on this device. */
    public static boolean isDiscordAppInstalled(@NonNull Context context) {
        android.content.pm.PackageManager pm = context.getPackageManager();
        for (String pkg : new String[]{"com.discord", "com.discord.canary", "com.discord.ptb"}) {
            try {
                pm.getPackageInfo(pkg, 0);
                return true;
            } catch (Throwable ignored) {}
        }
        return false;
    }

    public static void clearRichPresence() {
        if (!sSdkInitialized) return;
        try {
            nativeClearRichPresence();
        } catch (Throwable ignored) {}
    }

    // Native JNI declarations -- must match the exported symbols exactly.
    // nativeUpdateRichPresence's parameter order mirrors discord_bridge.cpp:
    // (jName, jDetails, jState, jLargeImage, jLargeText, jSmallImage, jSmallText,
    //  jLong, jInt, jLargeUrl, jDetailsUrl, jButton1Label, jButton1Url,
    //  jButton2Label, jButton2Url).
    private static native boolean nativeInit(long applicationId);
    private static native void nativeShutdown();
    private static native void nativeRunCallbacks();
    private static native boolean nativeUpdateRichPresence(
            String name,
            String details,
            String state,
            String largeImage,
            String largeText,
            String smallImage,
            String smallText,
            long startTimestampMs,
            int statusDisplayType,
            String largeUrl,
            String detailsUrl,
            String button1Label, String button1Url,
            String button2Label, String button2Url);
    private static native void nativeClearRichPresence();
}
