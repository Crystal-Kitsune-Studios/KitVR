package com.crystalkitsune.kitvr;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;

public final class HubSettingsProvider extends ContentProvider {
    @Override public boolean onCreate() { return true; }

    @Override
    public Bundle call(String method, String arg, Bundle extras) {
        if (!"save".equals(method) || extras == null || getContext() == null) {
            throw new IllegalArgumentException("Invalid Hub settings request");
        }
        int volume = extras.getInt("volume", -1);
        if (volume < 0 || volume > 100) throw new IllegalArgumentException("Invalid ambience volume");
        boolean saved = getContext().getSharedPreferences("MainActivity", 0).edit()
                .putBoolean("hub_day_cycle", extras.getBoolean("day_cycle"))
                .putBoolean("boot_desktop", extras.getBoolean("boot_desktop"))
                .putBoolean("hub_ambient_mute", extras.getBoolean("mute"))
                .putInt("hub_ambient_volume", volume)
                .commit();
        Bundle result = new Bundle();
        result.putBoolean("saved", saved);
        return result;
    }

    @Override public Cursor query(Uri uri, String[] projection, String selection,
                                  String[] selectionArgs, String sortOrder) {
        throw new UnsupportedOperationException();
    }
    @Override public String getType(Uri uri) { return null; }
    @Override public Uri insert(Uri uri, ContentValues values) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri uri, String selection, String[] args) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri uri, ContentValues values, String selection, String[] args) {
        throw new UnsupportedOperationException();
    }
}
