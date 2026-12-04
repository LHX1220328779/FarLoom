package com.limelight;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.util.Base64;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.ref.WeakReference;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.KeyStore;
import java.security.cert.CertificateFactory;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;

import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.SSLContext;
import javax.net.ssl.TrustManagerFactory;

/**
 * Explicit user initiated updates. The build selects one HTTPS origin; a feed never changes it.
 * TLS authenticates the feed, SHA-256 binds the bytes, and the installed APK signer binds identity.
 * PackageInstaller owns the final confirmation and replacement, preserving application data.
 */
public final class FarLoomUpdater implements AutoCloseable {
    private static final long MAX_APK_BYTES = 256L * 1024 * 1024;
    private static final String INSTALL_PREFS = "farloom-update-install";
    private static WeakReference<FarLoomUpdater> active = new WeakReference<>(null);

    public interface Listener { void onResult(Result result); }

    public static final class Candidate {
        public final String versionName, channel;
        public final long versionCode, bytes;
        private final URL url;
        private final String sha256;

        private Candidate(String name, long code, long size, String channel, URL url, String hash) {
            versionName = name;
            versionCode = code;
            bytes = size;
            this.channel = channel;
            this.url = url;
            sha256 = hash;
        }
    }

    public static final class Result {
        public final String state, message;
        public final Candidate candidate;
        public final long downloadedBytes, totalBytes;

        private Result(String state, String message, Candidate candidate, long downloaded, long total) {
            this.state = state;
            this.message = message;
            this.candidate = candidate;
            downloadedBytes = downloaded;
            totalBytes = total;
        }
    }

    private final Activity activity;
    private final Listener listener;
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final AtomicBoolean busy = new AtomicBoolean();
    private volatile boolean closed;
    private volatile HttpsURLConnection connection;
    private volatile Candidate offered;
    private volatile int installSession = -1;
    private volatile boolean confirmationLaunched;

    public FarLoomUpdater(Activity activity, Listener listener) {
        this.activity = activity;
        this.listener = listener;
        active = new WeakReference<>(this);
    }

    public void check() {
        if (closed || !busy.compareAndSet(false, true)) return;
        offered = null;
        emit("checking", "正在检查更新…", null, 0);
        worker.execute(() -> {
            try {
                String feed = BuildConfig.FARLOOM_UPDATE_MANIFEST_URL.trim();
                if (feed.isEmpty()) {
                    emit("not_configured", "尚未配置可信更新源。", null, 0);
                    return;
                }
                URL manifestUrl = secureUrl(feed);
                JSONObject json;
                HttpsURLConnection conn = connect(manifestUrl);
                try (InputStream in = conn.getInputStream();
                     ByteArrayOutputStream data = new ByteArrayOutputStream()) {
                    byte[] block = new byte[4096];
                    int count;
                    while ((count = in.read(block)) != -1) {
                        ensureOpen();
                        if (data.size() + count > 65536) throw failure("更新信息过大。");
                        data.write(block, 0, count);
                    }
                    json = new JSONObject(data.toString(StandardCharsets.UTF_8.name()));
                } finally {
                    disconnect(conn);
                }
                if (number(json, "schema") != 1 ||
                        !activity.getPackageName().equals(json.getString("package")) ||
                        !BuildConfig.FARLOOM_UPDATE_CHANNEL.equals(json.getString("channel"))) {
                    throw failure("更新源与当前应用或更新通道不匹配。");
                }
                long code = number(json, "versionCode");
                if (code <= 0) throw failure("更新版本信息无效。");
                if (code <= version(installed())) {
                    emit("up_to_date", "当前已是最新版本。", null, 0);
                    return;
                }
                long bytes = number(json, "size");
                String name = json.getString("versionName");
                String hash = json.getString("sha256");
                URL apk = secureUrl(json.getString("url"));
                if (bytes <= 0 || bytes > MAX_APK_BYTES || name.isEmpty() || name.length() > 100 ||
                        !hash.matches("[0-9a-f]{64}") || !sameOrigin(manifestUrl, apk)) {
                    throw failure("更新文件信息无效，或文件不属于可信更新源。");
                }
                Candidate candidate = new Candidate(name, code, bytes,
                        BuildConfig.FARLOOM_UPDATE_CHANNEL, apk, hash);
                offered = candidate;
                emit("available", "发现新版本 " + name + "。确认后下载并交由 Android 安装。", candidate, 0);
            } catch (Exception e) {
                reportFailure(e, null, "无法检查更新，请检查网络后重试。");
            } finally {
                busy.set(false);
            }
        });
    }

    /** Only the immutable candidate returned by this instance's last check is accepted. */
    public void downloadAndInstall(Candidate candidate) {
        if (closed || busy.get()) return;
        if (candidate == null || candidate != offered) {
            emit("error", "更新信息已失效，请重新检查。", null, 0);
            return;
        }
        if (!canInstall()) {
            emit("install_permission_required", "请允许远岚安装应用，再返回此页确认下载。", candidate, 0);
            return;
        }
        if (!busy.compareAndSet(false, true)) return;
        emit("downloading", "正在下载更新…", candidate, 0);
        worker.execute(() -> {
            File apk = null;
            PackageInstaller.Session session = null;
            int sessionId = -1;
            boolean commitScheduled = false;
            try {
                ensureOpen();
                if (candidate.versionCode <= version(installed())) throw failure("版本已变化，请重新检查更新。");
                apk = File.createTempFile("farloom-update-", ".apk", activity.getCacheDir());
                MessageDigest digest = MessageDigest.getInstance("SHA-256");
                HttpsURLConnection conn = connect(candidate.url);
                long received = 0, lastProgress = 0;
                try (InputStream in = conn.getInputStream(); OutputStream out = new FileOutputStream(apk)) {
                    String length = conn.getHeaderField("Content-Length");
                    if (length != null && Long.parseLong(length) != candidate.bytes) throw failure("更新文件大小不匹配。");
                    byte[] block = new byte[65536];
                    int count;
                    while ((count = in.read(block)) != -1) {
                        ensureOpen();
                        received += count;
                        if (received > candidate.bytes) throw failure("更新文件大小不匹配。");
                        digest.update(block, 0, count);
                        out.write(block, 0, count);
                        long now = android.os.SystemClock.elapsedRealtime();
                        if (now - lastProgress >= 250) {
                            emit("downloading", "正在下载更新…", candidate, received);
                            lastProgress = now;
                        }
                    }
                } finally {
                    disconnect(conn);
                }
                if (received != candidate.bytes || !candidate.sha256.equals(hex(digest.digest()))) {
                    throw failure("更新文件校验失败，请重新检查更新。");
                }
                verifyArchive(apk, candidate);
                ensureOpen();
                PackageInstaller installer = activity.getPackageManager().getPackageInstaller();
                PackageInstaller.SessionParams params =
                        new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
                params.setAppPackageName(activity.getPackageName());
                params.setSize(candidate.bytes);
                if (Build.VERSION.SDK_INT >= 31) {
                    params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_REQUIRED);
                }
                sessionId = installer.createSession(params);
                session = installer.openSession(sessionId);
                try (InputStream in = new FileInputStream(apk);
                     OutputStream out = session.openWrite("base.apk", 0, candidate.bytes)) {
                    byte[] block = new byte[65536];
                    int count;
                    while ((count = in.read(block)) != -1) {
                        ensureOpen();
                        out.write(block, 0, count);
                    }
                    session.fsync(out);
                }
                // Recheck installed identity/version immediately before handing off to Android.
                verifyArchive(apk, candidate);
                ensureOpen();
                final int readyId = sessionId;
                final PackageInstaller.Session readySession = session;
                activity.runOnUiThread(() -> commit(readyId, readySession, candidate));
                commitScheduled = true;
            } catch (Exception e) {
                reportFailure(e, candidate, "无法下载或准备安装，请检查网络和存储空间后重试。");
            } finally {
                if (apk != null) apk.delete();
                if (!commitScheduled) {
                    if (session != null) session.close();
                    abandon(activity, sessionId);
                    busy.set(false);
                }
            }
        });
    }

    /** Called only by an explicit user action. It never downloads or starts an install. */
    public void requestInstallPermission() {
        if (closed || busy.get()) return;
        if (Build.VERSION.SDK_INT >= 26) {
            try {
                activity.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                        Uri.parse("package:" + activity.getPackageName())));
            } catch (RuntimeException e) {
                emit("error", "无法打开安装权限设置，请在系统设置中允许远岚安装应用。", offered, 0);
            }
        }
    }

    private void commit(int id, PackageInstaller.Session session, Candidate candidate) {
        try {
            if (closed || activity.isFinishing() || activity.isDestroyed() || !activity.hasWindowFocus()) {
                throw failure("已取消安装，请返回更新页重试。");
            }
            if (!canInstall()) throw failure("安装权限已关闭，请允许远岚安装应用后重试。");
            Intent callback = new Intent(activity, InstallReceiver.class)
                    .setAction(activity.getPackageName() + ".UPDATE_INSTALL_RESULT")
                    .putExtra("expectedSession", id);
            int flags = PendingIntent.FLAG_UPDATE_CURRENT;
            if (Build.VERSION.SDK_INT >= 31) flags |= PendingIntent.FLAG_MUTABLE;
            PendingIntent result = PendingIntent.getBroadcast(activity, id, callback, flags);
            installSession = id;
            activity.getSharedPreferences(INSTALL_PREFS, Context.MODE_PRIVATE).edit()
                    .putInt("session", id).apply();
            emit("pending_user_confirmation", "等待 Android 显示安装确认。", candidate, candidate.bytes);
            session.commit(result.getIntentSender());
        } catch (Exception e) {
            abandon(activity, id);
            clearPending();
            reportFailure(e, candidate, "无法启动 Android 安装确认，请重试。");
            busy.set(false);
        } finally {
            session.close();
        }
    }

    private boolean canInstall() {
        return Build.VERSION.SDK_INT < 26 || activity.getPackageManager().canRequestPackageInstalls();
    }

    private void verifyArchive(File file, Candidate candidate) throws Exception {
        PackageManager pm = activity.getPackageManager();
        PackageInfo archive = pm.getPackageArchiveInfo(file.getAbsolutePath(), signatureFlags());
        PackageInfo current = installed();
        if (archive == null || !activity.getPackageName().equals(archive.packageName) ||
                version(archive) != candidate.versionCode || version(archive) <= version(current) ||
                !candidate.versionName.equals(archive.versionName)) {
            throw failure("安装包的应用身份或版本与更新信息不匹配。");
        }
        Set<String> currentSigners = signers(current);
        if (currentSigners.isEmpty() || !currentSigners.equals(signers(archive))) {
            throw failure("安装包签名与当前应用不一致，已拒绝更新。");
        }
    }

    private PackageInfo installed() throws PackageManager.NameNotFoundException {
        return activity.getPackageManager().getPackageInfo(activity.getPackageName(), signatureFlags());
    }

    private static int signatureFlags() {
        return Build.VERSION.SDK_INT >= 28 ? PackageManager.GET_SIGNING_CERTIFICATES : PackageManager.GET_SIGNATURES;
    }

    private static long version(PackageInfo info) {
        return Build.VERSION.SDK_INT >= 28 ? info.getLongVersionCode() : info.versionCode;
    }

    private static Set<String> signers(PackageInfo info) throws Exception {
        Signature[] signatures = Build.VERSION.SDK_INT >= 28
                ? (info.signingInfo == null ? null : info.signingInfo.getApkContentsSigners()) : info.signatures;
        Set<String> result = new HashSet<>();
        if (signatures != null) {
            for (Signature signature : signatures) {
                result.add(hex(MessageDigest.getInstance("SHA-256").digest(signature.toByteArray())));
            }
        }
        return result;
    }

    private HttpsURLConnection connect(URL url) throws Exception {
        ensureOpen();
        HttpsURLConnection conn = (HttpsURLConnection) url.openConnection();
        connection = conn;
        try {
            if (BuildConfig.DEBUG && !BuildConfig.FARLOOM_QA_UPDATE_CA_DER.isEmpty()) {
                // An opt-in QA build trusts precisely this public X.509 anchor for updates only.
                // HttpsURLConnection's standard hostname verification still applies (including SAN).
                byte[] der = Base64.decode(BuildConfig.FARLOOM_QA_UPDATE_CA_DER, Base64.DEFAULT);
                KeyStore anchors = KeyStore.getInstance(KeyStore.getDefaultType());
                anchors.load(null);
                anchors.setCertificateEntry("qa-update", CertificateFactory.getInstance("X.509")
                        .generateCertificate(new ByteArrayInputStream(der)));
                TrustManagerFactory trust = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());
                trust.init(anchors);
                SSLContext tls = SSLContext.getInstance("TLS");
                tls.init(null, trust.getTrustManagers(), null);
                conn.setSSLSocketFactory(tls.getSocketFactory());
            }
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(15000);
            conn.setReadTimeout(15000);
            conn.setRequestProperty("Accept-Encoding", "identity");
            if (conn.getResponseCode() != 200) throw failure("可信更新源暂不可用，请稍后重试。");
            ensureOpen();
            return conn;
        } catch (Exception error) {
            disconnect(conn);
            throw error;
        }
    }

    private void disconnect(HttpsURLConnection conn) {
        conn.disconnect();
        if (connection == conn) connection = null;
    }

    private static URL secureUrl(String value) throws Exception {
        URL url = new URL(value);
        if (!"https".equalsIgnoreCase(url.getProtocol()) || url.getHost().isEmpty() ||
                url.getUserInfo() != null || url.getRef() != null) {
            throw failure("更新源必须使用可信 HTTPS 地址。");
        }
        return url;
    }

    private static boolean sameOrigin(URL left, URL right) {
        return left.getHost().equalsIgnoreCase(right.getHost()) &&
                (left.getPort() == -1 ? 443 : left.getPort()) == (right.getPort() == -1 ? 443 : right.getPort());
    }

    private static long number(JSONObject json, String key) throws Exception {
        Object value = json.get(key);
        if (!(value instanceof Integer) && !(value instanceof Long)) throw failure("更新版本信息无效。");
        return ((Number) value).longValue();
    }

    private static String hex(byte[] data) {
        StringBuilder text = new StringBuilder(data.length * 2);
        for (byte value : data) text.append(String.format(java.util.Locale.ROOT, "%02x", value & 255));
        return text.toString();
    }

    private void ensureOpen() throws InterruptedException {
        if (closed || Thread.currentThread().isInterrupted()) throw new InterruptedException();
    }

    private static Exception failure(String message) { return new UpdateFailure(message); }
    private static final class UpdateFailure extends Exception {
        UpdateFailure(String message) { super(message); }
    }

    private void reportFailure(Exception error, Candidate candidate, String fallback) {
        if (!closed) emit("error", error instanceof UpdateFailure ? error.getMessage() : fallback, candidate, 0);
    }

    private void emit(String state, String message, Candidate candidate, long downloaded) {
        Result result = new Result(state, message, candidate, downloaded, candidate == null ? 0 : candidate.bytes);
        activity.runOnUiThread(() -> {
            if (!closed) listener.onResult(result);
        });
    }

    private void clearPending() {
        installSession = -1;
        activity.getSharedPreferences(INSTALL_PREFS, Context.MODE_PRIVATE).edit().remove("session").apply();
    }

    private static void abandon(Context context, int id) {
        if (id < 0) return;
        try { context.getPackageManager().getPackageInstaller().abandonSession(id); }
        catch (RuntimeException ignored) { /* Already finished or Android removed it. */ }
    }

    @Override public void close() {
        closed = true;
        worker.shutdownNow();
        HttpsURLConnection conn = connection;
        if (conn != null) conn.disconnect();
        if (!confirmationLaunched && installSession >= 0) {
            abandon(activity, installSession);
            clearPending();
        }
        if (active.get() == this) active.clear();
    }

    /** Explicit, non-exported callback, reachable only through the install session's PendingIntent. */
    public static final class InstallReceiver extends BroadcastReceiver {
        @Override public void onReceive(Context context, Intent intent) {
            int id = intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, -1);
            int expected = context.getSharedPreferences(INSTALL_PREFS, Context.MODE_PRIVATE).getInt("session", -1);
            if (id < 0 || id != expected || id != intent.getIntExtra("expectedSession", -1)) return;
            FarLoomUpdater owner = active.get();
            int status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
            if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                Intent confirmation = intent.getParcelableExtra(Intent.EXTRA_INTENT);
                if (owner != null && !owner.closed && owner.installSession == id && confirmation != null &&
                        !owner.activity.isFinishing() && !owner.activity.isDestroyed() && owner.activity.hasWindowFocus()) {
                    try {
                        owner.confirmationLaunched = true;
                        owner.activity.startActivity(confirmation);
                        owner.emit("pending_user_confirmation", "请在 Android 界面确认安装；取消会保留当前版本。",
                                owner.offered, owner.offered == null ? 0 : owner.offered.bytes);
                        return;
                    } catch (RuntimeException ignored) { /* Report and abandon below. */ }
                }
                abandon(context, id);
                if (owner != null) {
                    owner.clearPending();
                    owner.busy.set(false);
                    owner.emit("cancelled", "安装已取消，请返回更新页重试。", owner.offered, 0);
                } else {
                    context.getSharedPreferences(INSTALL_PREFS, Context.MODE_PRIVATE).edit().remove("session").apply();
                }
                return;
            }
            context.getSharedPreferences(INSTALL_PREFS, Context.MODE_PRIVATE).edit().remove("session").apply();
            if (owner == null || owner.closed || owner.installSession != id) return;
            owner.installSession = -1;
            owner.busy.set(false);
            String state = status == PackageInstaller.STATUS_SUCCESS ? "installed" :
                    status == PackageInstaller.STATUS_FAILURE_ABORTED ? "cancelled" : "error";
            String message = status == PackageInstaller.STATUS_SUCCESS ? "更新已安装。" :
                    status == PackageInstaller.STATUS_FAILURE_ABORTED ? "已取消安装，当前版本保持不变。" :
                            "Android 未完成安装，当前版本保持不变，请重试。";
            owner.emit(state, message, owner.offered, 0);
        }
    }
}
