package com.crystalkitsune.kitvr;

import android.app.NativeActivity;
import android.content.res.AssetFileDescriptor;
import android.content.Intent;
import android.media.AudioAttributes;
import android.media.MediaPlayer;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.widget.Toast;

import java.io.File;
import java.io.IOException;

public final class KitVrActivity extends NativeActivity {
    private static final String TAG = "KitVR";
    private static final String WAIT_TRACK = "kitvr_waiting.mp3";
    private static final float WAIT_VOLUME = 0.18f;
    private static final long FADE_MS = 900;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private MediaPlayer waitPlayer;
    private MediaPlayer hubPlayer;
    private boolean waitingForVideo;
    private boolean hubActive;
    private boolean resumed;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        hubActive = !"1".equals(getIntent().getStringExtra("boot_desktop"));
        waitingForVideo = !hubActive && getIntent().getBooleanExtra("waiting_music", true);
        if (waitingForVideo) startWaitingMusic();
    }

    public void fadeWaitingMusic() {
        mainHandler.post(() -> {
            if (!waitingForVideo) return;
            waitingForVideo = false;
            MediaPlayer player = waitPlayer;
            if (player == null) return;

            long fadeStart = SystemClock.uptimeMillis();
            Runnable fade = new Runnable() {
                @Override
                public void run() {
                    if (waitPlayer != player) return;
                    float progress = Math.min(1.0f,
                            (float) (SystemClock.uptimeMillis() - fadeStart) / FADE_MS);
                    float volume = WAIT_VOLUME * (1.0f - progress);
                    player.setVolume(volume, volume);
                    if (progress >= 1.0f) {
                        releaseWaitingMusic();
                    } else {
                        mainHandler.postDelayed(this, 30);
                    }

                }
            };
            fade.run();
        });
    }

    public void showCurvedDesktopUnavailable() {
        mainHandler.post(() -> Toast.makeText(this,
                "Curved desktop is unavailable; using the flat screen.", Toast.LENGTH_LONG).show());
    }

    public void openHubSettings() {
        mainHandler.post(() -> {
            startActivity(new Intent(this, MainActivity.class));
            finish();
        });
    }

    public void showScannerUnavailable() {
        mainHandler.post(() -> Toast.makeText(this,
                "Scanner and floating windows are not available yet.", Toast.LENGTH_LONG).show());
    }

    public void showHubUnavailable() {
        stopHubAmbient();
        mainHandler.post(() -> Toast.makeText(this,
                "Hub is unavailable; starting the desktop instead.", Toast.LENGTH_LONG).show());
    }

    public void showPassthroughUnavailableAndQuit() {
        mainHandler.post(() -> {
            Toast.makeText(this, "Passthrough is unavailable; exiting KitVR.", Toast.LENGTH_LONG).show();
            mainHandler.postDelayed(this::finish, 1800);
        });
    }

    public void startHubAmbient() {
        mainHandler.post(() -> {
            hubActive = true;
            playHubAmbient();
        });
    }

    public void stopHubAmbient() {
        mainHandler.post(() -> {
            hubActive = false;
            releaseHubAmbient();
        });
    }

    public void applyHubSettings(boolean cycle, boolean bootDesktop, boolean mute, int volume) {
        mainHandler.post(() -> {
            int safeVolume = Math.max(0, Math.min(100, volume));
            Bundle values = new Bundle();
            values.putBoolean("day_cycle", cycle);
            values.putBoolean("boot_desktop", bootDesktop);
            values.putBoolean("mute", mute);
            values.putInt("volume", safeVolume);
            Bundle result;
            try {
                Uri provider = Uri.parse("content://" + getPackageName() + ".hub-settings");
                result = getContentResolver().call(provider, "save", null, values);
            } catch (RuntimeException error) {
                Log.e(TAG, "Cannot persist Hub settings", error);
                Toast.makeText(this, "Could not save Hub settings.", Toast.LENGTH_LONG).show();
                return;
            }
            if (result == null || !result.getBoolean("saved")) {
                Log.e(TAG, "Hub settings provider could not save preferences");
                Toast.makeText(this, "Could not save Hub settings.", Toast.LENGTH_LONG).show();
                return;
            }
            getIntent().putExtra("hub_ambient_mute", mute);
            getIntent().putExtra("hub_ambient_volume", safeVolume);
            releaseHubAmbient();
            playHubAmbient();
        });
    }

    private void playHubAmbient() {
        if (!resumed || !hubActive || hubPlayer != null ||
                getIntent().getBooleanExtra("hub_ambient_mute", false)) return;
        File directory = getExternalFilesDir(null);
        File track = directory == null ? null : new File(directory, "hub/ambient.mp3");
        if (track != null && !track.isFile()) track = new File(directory, "hub/ambient.ogg");
        if (track == null || !track.isFile()) {
            Log.i(TAG, "Hub ambience not installed: expected app external files/hub/ambient.mp3 or ambient.ogg");
            return;
        }
        try {
            MediaPlayer player = new MediaPlayer();
            hubPlayer = player;
            player.setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build());
            player.setLooping(true);
            player.setOnPreparedListener(prepared -> {
                if (hubPlayer != prepared || !resumed || !hubActive) return;
                float volume = Math.max(0, Math.min(100,
                        getIntent().getIntExtra("hub_ambient_volume", 10))) / 100.0f;
                prepared.setVolume(volume, volume);
                prepared.start();
            });
            player.setOnErrorListener((failed, what, extra) -> {
                Log.e(TAG, "Hub ambience playback failed: " + what + ", " + extra);
                releaseHubAmbient();
                return true;
            });
            player.setDataSource(track.getAbsolutePath());
            player.prepareAsync();
        } catch (IOException | IllegalArgumentException | IllegalStateException error) {
            Log.e(TAG, "Cannot start Hub ambience", error);
            releaseHubAmbient();
        }
    }

    private void releaseHubAmbient() {
        if (hubPlayer == null) return;
        hubPlayer.release();
        hubPlayer = null;
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        playHubAmbient();
    }

    @Override
    protected void onPause() {
        resumed = false;
        releaseHubAmbient();
        super.onPause();
    }

    private void startWaitingMusic() {
        try (AssetFileDescriptor asset = getAssets().openFd(WAIT_TRACK)) {
            MediaPlayer player = new MediaPlayer();
            waitPlayer = player;
            player.setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build());
            player.setLooping(true);
            player.setOnPreparedListener(prepared -> {
                if (waitingForVideo && waitPlayer == prepared) {
                    prepared.setVolume(WAIT_VOLUME, WAIT_VOLUME);
                    prepared.start();
                }
            });
            player.setOnErrorListener((failed, what, extra) -> {
                releaseWaitingMusic();
                releaseHubAmbient();
                return true;
            });
            player.setDataSource(asset.getFileDescriptor(), asset.getStartOffset(), asset.getLength());
            player.prepareAsync();
        } catch (Exception ignored) {
            releaseWaitingMusic();
        }
    }

    private void releaseWaitingMusic() {
        MediaPlayer player = waitPlayer;
        waitPlayer = null;
        if (player == null) return;
        try {
            if (player.isPlaying()) player.stop();
        } catch (IllegalStateException ignored) {
        }
        player.release();
    }

    @Override
    protected void onDestroy() {
        mainHandler.removeCallbacksAndMessages(null);
        releaseWaitingMusic();
        super.onDestroy();
    }
}
