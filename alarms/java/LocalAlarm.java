package com.ziran.modules;

import java.util.GregorianCalendar;
import java.util.TimeZone;

/** Local one-shots must also resolve when a broadcast starts a cold process. */
final class LocalAlarm {
    private LocalAlarm() {
    }

    static long resolve(int date, int minute, TimeZone zone) {
        if (minute < 0 || minute >= 1440 || date < 19700101 || date > 99991231) {
            return 0;
        }
        GregorianCalendar utc = new GregorianCalendar(TimeZone.getTimeZone("UTC"));
        utc.clear();
        utc.setLenient(false);
        utc.set(date / 10000, date / 100 % 100 - 1, date % 100);
        long midnight;
        try {
            midnight = utc.getTimeInMillis();
        } catch (IllegalArgumentException invalidDate) {
            return 0;
        }
        // Check both sides of a transition. Trying the larger offset first
        // selects the first instant of a fold. A gap advances only within date.
        long requested = midnight + minute * 60000L;
        int before = zone.getOffset(requested - 86400000L);
        int after = zone.getOffset(requested + 86400000L);
        for (long wall = requested; wall < midnight + 86400000L; wall += 60000L) {
            long early = wall - Math.max(before, after);
            if (early + zone.getOffset(early) == wall) {
                return early;
            }
            long late = wall - Math.min(before, after);
            if (late + zone.getOffset(late) == wall) {
                return late;
            }
        }
        return 0;
    }
}
