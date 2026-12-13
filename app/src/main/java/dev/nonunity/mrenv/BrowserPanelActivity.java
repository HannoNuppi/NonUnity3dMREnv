package dev.nonunity.mrenv;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;
import android.text.InputType;

import org.json.JSONException;
import org.json.JSONObject;
import org.json.JSONTokener;

import java.lang.ref.WeakReference;
import java.net.URI;
import java.util.Locale;

public final class BrowserPanelActivity extends Activity {
    private static final String EXTRA_URL = "browser_initial_url";
    private static volatile WeakReference<BrowserPanelActivity> current =
        new WeakReference<>(null);
    private static volatile String pageContext = "";

    private WebView webView;
    private EditText address;

    public static void open(Context context, String initialUrl) {
        Intent intent = new Intent(context, BrowserPanelActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
            Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        if (initialUrl != null && !initialUrl.trim().isEmpty()) {
            intent.putExtra(EXTRA_URL, initialUrl.trim());
        }
        try {
            context.startActivity(intent);
        } catch (Exception e) {
            Toast.makeText(context, "Browser-Fenster konnte nicht geöffnet werden: " +
                e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    public static String getCurrentPageContext() {
        return pageContext;
    }

    public static void executeAssistantCommand(Context context, JSONObject command) {
        executeAssistantCommand(context, command, null);
    }

    public static void executeAssistantCommand(Context context, JSONObject command,
                                               Runnable onComplete) {
        if (command == null) {
            if (onComplete != null) onComplete.run();
            return;
        }
        String action = command.optString("action", "").trim().toLowerCase(Locale.US);
        String value = command.optString("value", command.optString("url", "")).trim();

        if ("open".equals(action)) {
            String safe = normalizeWebUrl(value);
            if (safe == null) {
                Toast.makeText(context, "Die KI hat eine ungültige Browser-Adresse vorgeschlagen.",
                    Toast.LENGTH_LONG).show();
                if (onComplete != null) onComplete.run();
                return;
            }
            BrowserPanelActivity panel = current.get();
            if (panel != null) {
                panel.runOnUiThread(() -> {
                    panel.loadPage(safe);
                    if (onComplete != null) onComplete.run();
                });
            } else {
                open(context, safe);
                if (onComplete != null) onComplete.run();
            }
            return;
        }

        if ("open_external".equals(action)) {
            String safe = normalizeWebUrl(value);
            if (safe == null) {
                Toast.makeText(context, "Die externe Browser-Adresse ist ungültig.",
                    Toast.LENGTH_LONG).show();
                if (onComplete != null) onComplete.run();
                return;
            }
            if (!(context instanceof Activity)) {
                Toast.makeText(context, "Zum Öffnen einer externen App ist eine Bestätigung im Fenster nötig.",
                    Toast.LENGTH_LONG).show();
                if (onComplete != null) onComplete.run();
                return;
            }
            Activity activity = (Activity)context;
            Runnable confirm = () -> {
                if (activity.isFinishing() || activity.isDestroyed()) {
                    if (onComplete != null) onComplete.run();
                    return;
                }
                AlertDialog dialog = new AlertDialog.Builder(activity)
                    .setTitle("Externen Browser öffnen?")
                    .setMessage("Die KI möchte diese Adresse in einer anderen Android-App öffnen:\n\n" +
                        safe + "\n\nMöchtest du fortfahren?")
                    .setPositiveButton("Öffnen", (d, w) -> {
                        openInSystemBrowser(activity, safe);
                        if (onComplete != null) onComplete.run();
                    })
                    .setNegativeButton("Abbrechen", (d, w) -> {
                        if (onComplete != null) onComplete.run();
                    })
                    .create();
                dialog.setOnCancelListener(d -> {
                    if (onComplete != null) onComplete.run();
                });
                dialog.show();
            };
            activity.runOnUiThread(confirm);
            return;
        }

        BrowserPanelActivity panel = current.get();
        if (panel == null) {
            Toast.makeText(context, "Öffne zuerst das Browser-Fenster, damit die KI es bedienen kann.",
                Toast.LENGTH_LONG).show();
            if (onComplete != null) onComplete.run();
            return;
        }
        panel.runOnUiThread(() -> {
            panel.runWebAction(action, value);
            if (onComplete != null) onComplete.run();
        });
    }

    private static void openInSystemBrowser(Context context, String url) {
        Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            context.startActivity(intent);
        } catch (Exception e) {
            Toast.makeText(context, "Kein geeigneter Browser gefunden: " + e.getMessage(),
                Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        current = new WeakReference<>(this);
        buildBrowserUi();
        String initial = getIntent() == null ? "" : getIntent().getStringExtra(EXTRA_URL);
        if (initial == null || initial.trim().isEmpty()) initial = "https://www.google.com/";
        loadPage(initial);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        String url = intent == null ? null : intent.getStringExtra(EXTRA_URL);
        if (url != null && !url.trim().isEmpty()) loadPage(url);
    }

    private void buildBrowserUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(13, 20, 29));
        root.setPadding(10, 8, 10, 8);

        TextView hint = new TextView(this);
        hint.setText("KI-Browser  ·  Die KI kann navigieren, scrollen, Links öffnen und Text eingeben. Formulare werden nicht automatisch abgesendet.");
        hint.setTextColor(Color.rgb(205, 220, 232));
        hint.setTextSize(13);
        hint.setPadding(8, 2, 8, 8);
        root.addView(hint, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout toolbar = new LinearLayout(this);
        toolbar.setOrientation(LinearLayout.HORIZONTAL);
        toolbar.setGravity(Gravity.CENTER_VERTICAL);

        addButton(toolbar, "‹", v -> { if (webView.canGoBack()) webView.goBack(); });
        addButton(toolbar, "›", v -> { if (webView.canGoForward()) webView.goForward(); });
        addButton(toolbar, "↻", v -> webView.reload());

        address = new EditText(this);
        address.setSingleLine(true);
        address.setTextSize(14);
        address.setTextColor(Color.WHITE);
        address.setHintTextColor(Color.LTGRAY);
        address.setHint("https://...");
        address.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        address.setImeOptions(EditorInfo.IME_ACTION_GO);
        address.setSelectAllOnFocus(true);
        LinearLayout.LayoutParams addressParams = new LinearLayout.LayoutParams(
            0, dp(46), 1.0f);
        addressParams.setMargins(dp(4), 0, dp(4), 0);
        toolbar.addView(address, addressParams);
        address.setOnEditorActionListener((view, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_GO) {
                loadPage(address.getText().toString());
                return true;
            }
            return false;
        });

        addButton(toolbar, "GO", v -> loadPage(address.getText().toString()));
        addButton(toolbar, "System", v -> {
            String url = webView.getUrl();
            if (url != null) openInSystemBrowser(this, url);
        });
        addButton(toolbar, "×", v -> finish());
        root.addView(toolbar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        webView = new WebView(this);
        webView.setBackgroundColor(Color.WHITE);
        webView.setWebChromeClient(new WebChromeClient());
        webView.getSettings().setJavaScriptEnabled(true);
        webView.getSettings().setDomStorageEnabled(true);
        webView.getSettings().setAllowFileAccess(false);
        webView.getSettings().setAllowContentAccess(false);
        webView.getSettings().setJavaScriptCanOpenWindowsAutomatically(false);
        webView.getSettings().setSupportMultipleWindows(false);
        webView.getSettings().setLoadsImagesAutomatically(true);
        webView.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                return !isSafeWebUrl(request.getUrl().toString());
            }

            @Override
            public boolean shouldOverrideUrlLoading(WebView view, String url) {
                return !isSafeWebUrl(url);
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                super.onPageFinished(view, url);
                if (address != null) address.setText(url);
                updatePageContext();
            }
        });

        root.addView(webView, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.0f));
        setContentView(root);
    }

    private void addButton(LinearLayout parent, String label, View.OnClickListener listener) {
        Button button = new Button(this);
        button.setText(label);
        button.setTextSize(12);
        button.setAllCaps(false);
        button.setOnClickListener(listener);
        parent.addView(button, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(46)));
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private void loadPage(String rawUrl) {
        String url = normalizeWebUrl(rawUrl);
        if (url == null) {
            Toast.makeText(this, "Bitte eine gültige http://- oder https://-Adresse eingeben.",
                Toast.LENGTH_LONG).show();
            return;
        }
        pageContext = "";
        address.setText(url);
        webView.loadUrl(url);
    }

    private void updatePageContext() {
        if (webView == null) return;
        webView.evaluateJavascript(
            "(function(){return JSON.stringify({title:document.title||'',text:(document.body?document.body.innerText:'').slice(0,6000)});})()",
            value -> {
                try {
                    Object decoded = new JSONTokener(value).nextValue();
                    JSONObject object;
                    if (decoded instanceof JSONObject) {
                        object = (JSONObject)decoded;
                    } else if (decoded instanceof String) {
                        object = new JSONObject((String)decoded);
                    } else {
                        return;
                    }
                    String title = object.optString("title", "");
                    String text = object.optString("text", "");
                    String url = webView == null ? "" : webView.getUrl();
                    pageContext = ("URL: " + url + "\nTitel: " + title + "\n" + text)
                        .substring(0, Math.min(6500,
                            ("URL: " + url + "\nTitel: " + title + "\n" + text).length()));
                } catch (Exception ignored) {
                    pageContext = "";
                }
            });
    }

    private void runWebAction(String action, String value) {
        if (webView == null) return;
        switch (action) {
            case "back":
                if (webView.canGoBack()) webView.goBack();
                break;
            case "forward":
                if (webView.canGoForward()) webView.goForward();
                break;
            case "reload":
                webView.reload();
                break;
            case "scroll": {
                int amount = "up".equalsIgnoreCase(value) ? -600 :
                    "down".equalsIgnoreCase(value) ? 600 : 0;
                if (amount == 0) {
                    try { amount = Math.max(-1000, Math.min(1000, Integer.parseInt(value))); }
                    catch (NumberFormatException ignored) { amount = 0; }
                }
                if (amount != 0) webView.evaluateJavascript(
                    "window.scrollBy({top:" + amount + ",behavior:'smooth'});", null);
                break;
            }
            case "type": {
                if (value.length() > 500) value = value.substring(0, 500);
                String quoted = JSONObject.quote(value);
                String script = "(function(v){" +
                    "var e=document.activeElement;" +
                    "function usable(x){if(!x)return false;var t=(x.type||'').toLowerCase();" +
                    "return (x.tagName==='TEXTAREA'||(x.tagName==='INPUT'&&" +
                    "['text','search','email','url','tel','number'].includes(t))||x.isContentEditable)&&" +
                    "t!=='password'&&t!=='hidden'&&x.getClientRects().length>0;}" +
                    "if(!usable(e))e=Array.from(document.querySelectorAll('input,textarea,[contenteditable=true]')).find(usable);" +
                    "if(!e)return 'NO_TEXT_FIELD';e.focus();" +
                    "if(e.isContentEditable)e.textContent=v;else e.value=v;" +
                    "e.dispatchEvent(new Event('input',{bubbles:true}));" +
                    "e.dispatchEvent(new Event('change',{bubbles:true}));return 'TEXT_ENTERED';" +
                    "})(" + quoted + ")";
                webView.evaluateJavascript(script, null);
                break;
            }
            case "close":
                finish();
                break;
            case "click_link": {
                if (value.isEmpty() || value.length() > 160) return;
                String script = "(function(t){" +
                    "var a=Array.from(document.querySelectorAll('a[href]')).find(x=>" +
                    "(x.innerText||x.getAttribute('aria-label')||'').trim().toLowerCase()===t.toLowerCase());" +
                    "if(!a)return 'LINK_NOT_FOUND';var u=new URL(a.href,location.href);" +
                    "if(u.protocol!=='http:'&&u.protocol!=='https:')return 'BLOCKED_PROTOCOL';" +
                    "location.href=u.href;return 'NAVIGATING';" +
                    "})(" + JSONObject.quote(value) + ")";
                webView.evaluateJavascript(script, null);
                break;
            }
            default:
                Toast.makeText(this, "Unbekannte Browser-Aktion: " + action,
                    Toast.LENGTH_SHORT).show();
                break;
        }
    }

    private static String normalizeWebUrl(String raw) {
        if (raw == null) return null;
        String value = raw.trim();
        if (value.isEmpty() || value.length() > 2048) return null;
        if (!value.matches("(?i)^https?://.*")) value = "https://" + value;
        try {
            URI uri = new URI(value);
            String scheme = uri.getScheme();
            if (uri.getHost() == null || uri.getRawUserInfo() != null ||
                (!"http".equalsIgnoreCase(scheme) && !"https".equalsIgnoreCase(scheme))) {
                return null;
            }
            return value;
        } catch (Exception e) {
            return null;
        }
    }

    private static boolean isSafeWebUrl(String url) {
        return normalizeWebUrl(url) != null;
    }

    @Override
    public void onBackPressed() {
        if (webView != null && webView.canGoBack()) webView.goBack();
        else super.onBackPressed();
    }

    @Override
    protected void onDestroy() {
        if (current.get() == this) current = new WeakReference<>(null);
        pageContext = "";
        if (webView != null) {
            webView.stopLoading();
            webView.setWebViewClient(null);
            webView.destroy();
            webView = null;
        }
        super.onDestroy();
    }
}
