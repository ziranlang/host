package com.ziran.modules;

import android.content.Context;
import android.location.LocationManager;
import android.os.Build;

/** Read the system switch without requesting a position or starting a listener. */
public final class LocationSettings {
    private final LocationManager manager;

    public LocationSettings(Context context) {
        manager = (LocationManager) context.getSystemService(Context.LOCATION_SERVICE);
    }

    public String call(String operation) {
        if ("available".equals(operation))
            return Boolean.toString(manager != null);
        if (!"enabled".equals(operation) || manager == null)
            return null;
        try {
            if (Build.VERSION.SDK_INT >= 28)
                return Boolean.toString(manager.isLocationEnabled());
            return Boolean.toString(
                manager.isProviderEnabled(LocationManager.NETWORK_PROVIDER)
                || manager.isProviderEnabled(LocationManager.GPS_PROVIDER));
        } catch (SecurityException denied) {
            return "SecurityException";
        }
    }

    public void close() {
    }
}
