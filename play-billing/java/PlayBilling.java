package com.ziran.modules;

import android.app.Activity;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import com.android.billingclient.api.BillingClient;
import com.android.billingclient.api.BillingClientStateListener;
import com.android.billingclient.api.BillingFlowParams;
import com.android.billingclient.api.BillingResult;
import com.android.billingclient.api.PendingPurchasesParams;
import com.android.billingclient.api.ProductDetails;
import com.android.billingclient.api.Purchase;
import com.android.billingclient.api.QueryProductDetailsParams;
import com.android.billingclient.api.QueryPurchasesParams;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** The Play edition's in-app BillingClient. Entity verifies and consumes purchases. */
public final class PlayBilling {
    private final BillingClient client;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final AtomicReference<Activity> window;
    private final String packageName;
    private final Set<String> wanted = new LinkedHashSet<>();
    private final Map<String, ProductDetails> products = new LinkedHashMap<>();
    private final Map<String, Purchase> purchases = new LinkedHashMap<>();
    private final Set<String> finished = new LinkedHashSet<>();
    private long connectAt, productsAt, purchasesAt, flowUntil, sequence;
    private boolean closed, connecting, queryingProducts, queryingPurchases, pending;
    private String error = "";

    public PlayBilling(Context context, AtomicReference<Activity> window) {
        this.window = window;
        packageName = context.getPackageName();
        client =
            BillingClient.newBuilder(context)
                .setListener(this::purchasesUpdated)
                .enablePendingPurchases(
                    PendingPurchasesParams.newBuilder().enableOneTimeProducts().build())
                .enableAutoServiceReconnection()
                .build();
    }

    public synchronized String call(String request) {
        if (closed) {
            return "{\"ready\":false,\"error\":\"unavailable\"}";
        }
        if (request.startsWith("products:")) {
            catalog(request.substring(9));
        } else if (request.startsWith("buy:")) {
            buy(request.substring(4));
        } else if (request.startsWith("done:")) {
            String token = request.substring(5);
            if (purchases.remove(token) != null) {
                finished.add(token);
                sequence++;
            }
        } else if (!request.equals("state")) {
            fail("request");
        }
        poll(SystemClock.elapsedRealtime());
        return state();
    }

    private void catalog(String list) {
        Set<String> requested = new LinkedHashSet<>();
        for (String id : list.split(",", -1)) {
            if (!id.matches("[a-z0-9][a-z0-9_.]{0,63}") || requested.size() >= 8) {
                fail("request");
                return;
            }
            requested.add(id);
        }
        if (!wanted.equals(requested)) {
            wanted.clear();
            wanted.addAll(requested);
            products.clear();
            productsAt = 0;
            sequence++;
        }
    }

    private void poll(long now) {
        if (!client.isReady()) {
            if (!connecting && now >= connectAt) {
                connecting = true;
                connectAt = now + 3000;
                main.post(this::connect);
            }
            return;
        }
        if (!wanted.isEmpty() && !queryingProducts && now >= productsAt) {
            queryingProducts = true;
            List<String> ids = new ArrayList<>(wanted);
            main.post(() -> queryProducts(ids));
        }
        if (!queryingPurchases && now >= purchasesAt) {
            queryingPurchases = true;
            main.post(this::queryPurchases);
        }
    }

    private synchronized void connect() {
        if (closed)
            return;
        client.startConnection(new BillingClientStateListener() {
            @Override
            public void onBillingSetupFinished(BillingResult result) {
                synchronized (PlayBilling.this) {
                    connecting = false;
                    if (closed)
                        return;
                    if (result.getResponseCode()
                        == BillingClient.BillingResponseCode.OK) {
                        error = "";
                        productsAt = purchasesAt = 0;
                        poll(SystemClock.elapsedRealtime());
                    } else {
                        error = describe(result);
                    }
                    sequence++;
                }
            }

            @Override
            public void onBillingServiceDisconnected() {
                synchronized (PlayBilling.this) {
                    connecting = false;
                    sequence++;
                }
            }
        });
    }

    private synchronized void queryProducts(List<String> ids) {
        if (closed)
            return;
        List<QueryProductDetailsParams.Product> query = new ArrayList<>();
        for (String id : ids) {
            query.add(QueryProductDetailsParams.Product.newBuilder()
                    .setProductId(id)
                    .setProductType(BillingClient.ProductType.INAPP)
                    .build());
        }
        client.queryProductDetailsAsync(QueryProductDetailsParams.newBuilder().setProductList(query).build(),
            (result, details) -> {
                synchronized (PlayBilling.this) {
                    queryingProducts = false;
                    if (closed || !wanted.equals(new LinkedHashSet<>(ids))) return;
                    if (result.getResponseCode() == BillingClient.BillingResponseCode.OK) {
            products.clear();
            for (ProductDetails item : details.getProductDetailsList()) {
                if (wanted.contains(item.getProductId())
                    && item.getOneTimePurchaseOfferDetails() != null) {
                    products.put(item.getProductId(), item);
                }
            }
            productsAt = SystemClock.elapsedRealtime() + 30000;
            error = "";
                    } else {
            products.clear();
            productsAt = SystemClock.elapsedRealtime() + 3000;
            error = describe(result);
                    }
                    sequence++;
    }
});
}

private synchronized void queryPurchases() {
    if (closed)
        return;
        client.queryPurchasesAsync(QueryPurchasesParams.newBuilder().setProductType(BillingClient.ProductType.INAPP).build(),
            (result, list) -> {
                synchronized (PlayBilling.this) {
                    queryingPurchases = false;
                    purchasesAt = SystemClock.elapsedRealtime() + 5000;
                    if (closed || result.getResponseCode() != BillingClient.BillingResponseCode.OK || list == null) return;
                    pending = remember(list);
                    sequence++;
}
});
}

private synchronized void purchasesUpdated(BillingResult result, List<Purchase> list) {
    if (closed)
        return;
    flowUntil = 0;
    int code = result.getResponseCode();
    if (code == BillingClient.BillingResponseCode.OK && list != null) {
        pending |= remember(list);
        error = "";
    } else if (code == BillingClient.BillingResponseCode.ITEM_ALREADY_OWNED) {
        purchasesAt = 0;
        poll(SystemClock.elapsedRealtime());
    } else {
        error = describe(result);
    }
    sequence++;
}

private boolean remember(List<Purchase> list) {
    boolean waiting = false;
    for (Purchase purchase : list) {
        String token = purchase.getPurchaseToken();
        int state = purchase.getPurchaseState();
        if (state == Purchase.PurchaseState.PENDING) {
            waiting = true;
        } else if (state == Purchase.PurchaseState.PURCHASED && !token.isEmpty()
            && !finished.contains(token)) {
            purchases.put(token, purchase);
        }
    }
    return waiting;
}

private void buy(String request) {
    int split = request.indexOf('|');
    if (split <= 0 || split == request.length() - 1
        || request.indexOf('|', split + 1) >= 0 || request.length() > 1024
        || request.indexOf('\0') >= 0) {
        fail("request");
        return;
    }
    ProductDetails product = products.get(request.substring(0, split));
    Activity activity = window.get();
    if (!client.isReady() || product == null || activity == null
        || SystemClock.elapsedRealtime() < flowUntil) {
        fail("unavailable");
        return;
    }
    ProductDetails.OneTimePurchaseOfferDetails offer =
        product.getOneTimePurchaseOfferDetails();
    BillingFlowParams.ProductDetailsParams.Builder item =
        BillingFlowParams.ProductDetailsParams.newBuilder().setProductDetails(product);
    if (offer != null && offer.getOfferToken() != null) {
        item.setOfferToken(offer.getOfferToken());
    }
    BillingFlowParams params =
        BillingFlowParams.newBuilder()
            .setProductDetailsParamsList(Collections.singletonList(item.build()))
            .setObfuscatedAccountId(accountBinding(request.substring(split + 1)))
            .build();
    error = "";
    flowUntil = SystemClock.elapsedRealtime() + 120000;
    main.post(() -> launch(activity, params));
}

private synchronized void launch(Activity activity, BillingFlowParams params) {
    if (closed)
        return;
    if (window.get() != activity || activity.isFinishing()
        || !activity.hasWindowFocus()) {
        flowUntil = 0;
        fail("unavailable");
        return;
    }
    BillingResult result = client.launchBillingFlow(activity, params);
    if (result.getResponseCode() != BillingClient.BillingResponseCode.OK) {
        flowUntil = 0;
        purchasesUpdated(result, null);
    }
}

static String accountBinding(String account) {
    try {
        byte[] digest = MessageDigest.getInstance("SHA-256").digest(
            account.getBytes(StandardCharsets.UTF_8));
        char[] hex = "0123456789abcdef".toCharArray();
        StringBuilder result = new StringBuilder(64);
        for (byte value : digest) {
            result.append(hex[(value & 255) >>> 4]).append(hex[value & 15]);
        }
        return result.toString();
    } catch (NoSuchAlgorithmException impossible) {
        throw new IllegalStateException(impossible);
    }
}

private static String describe(BillingResult result) {
    int code = result.getResponseCode();
    return code == BillingClient.BillingResponseCode.USER_CANCELED ? "cancelled"
                                                                   : "billing-" + code;
}

private void fail(String reason) {
    error = reason;
    sequence++;
}

private String state() {
    try {
        JSONArray catalog = new JSONArray(), outstanding = new JSONArray();
        for (ProductDetails product : products.values()) {
            ProductDetails.OneTimePurchaseOfferDetails offer =
                product.getOneTimePurchaseOfferDetails();
            catalog.put(new JSONObject()
                    .put("id", product.getProductId())
                    .put("price", offer.getFormattedPrice())
                    .put("micros", offer.getPriceAmountMicros())
                    .put("currency", offer.getPriceCurrencyCode()));
        }
        for (Purchase purchase : purchases.values()) {
            for (String product : purchase.getProducts()) {
                String binding = purchase.getAccountIdentifiers() == null
                    ? ""
                    : purchase.getAccountIdentifiers().getObfuscatedAccountId();
                outstanding.put(new JSONObject()
                        .put("product", product)
                        .put("token", purchase.getPurchaseToken())
                        .put("order",
                            purchase.getOrderId() == null ? "" : purchase.getOrderId())
                        .put("account", binding == null ? "" : binding));
            }
        }
        return new JSONObject()
            .put("sequence", sequence)
            .put("ready", client.isReady())
            .put("package", packageName)
            .put("error", error)
            .put("products", catalog)
            .put("purchases", outstanding)
            .put("pending", pending)
            .toString();
    } catch (JSONException impossible) {
        throw new IllegalStateException(impossible);
    }
}

public synchronized void close() {
    if (!closed) {
        closed = true;
        main.post(client::endConnection);
    }
}
}
