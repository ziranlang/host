package com.ziran.modules;

import java.time.Instant;
import java.util.TimeZone;

public final class LocalAlarmTest {
    private static void check(String zone, int day, int minute, String utc) {
        long expected = utc == null ? 0 : Instant.parse(utc).toEpochMilli();
        long actual = LocalAlarm.resolve(day, minute, TimeZone.getTimeZone(zone));
        if (actual != expected) {
            throw new AssertionError(zone + " " + day + " " + actual + " != " + expected);
        }
    }

    public static void main(String[] args) {
        check("America/New_York", 20240229, 480, "2024-02-29T13:00:00Z");
        check("Asia/Kathmandu", 20240229, 480, "2024-02-29T02:15:00Z");
        check("America/New_York", 20240310, 150, "2024-03-10T07:00:00Z");
        check("America/New_York", 20241103, 90, "2024-11-03T05:30:00Z");
        check("Australia/Lord_Howe", 20241006, 135, "2024-10-05T15:30:00Z");
        check("Australia/Lord_Howe", 20240407, 105, "2024-04-06T14:45:00Z");
        check("Pacific/Apia", 20111230, 480, null);
        check("UTC", 20240230, 480, null);
        check("UTC", 20240229, 1440, null);
        System.out.println("PASS local alarm travel, gaps, folds and missing dates");
    }
}
