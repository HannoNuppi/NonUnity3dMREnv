package dev.nonunity.mrenv;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.ProgressDialog;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Color;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URI;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

public final class SettingsPanelActivity extends Activity {
    private static final String PREFS = "mrenv_settings";
    private static final String EXTRA_PAGE = "settings_page";
    private static final String DEFAULT_PERSONA =
        "Du bist der Charakter, dessen 3D-Skin in dieser Mixed-Reality-Szene angezeigt wird. " +
        "Bleibe freundlich, antworte auf Deutsch und in deiner Rolle. " +
        "Nutze Kamerabilder nur, wenn sie übermittelt wurden.";

    private static final class LaunchableApp {
        final String label;
        final String packageName;
        final String className;

        LaunchableApp(String label, String packageName, String className) {
            this.label = label;
            this.packageName = packageName;
            this.className = className;
        }
    }

    private EditText hostField;
    private EditText portField;
    private EditText modelField;
    private EditText tokenField;
    private EditText voiceField;
    private EditText characterField;
    private EditText personaField;

    public static void open(Context context, String page) {
        Intent intent = new Intent(context, SettingsPanelActivity.class);
        intent.putExtra(EXTRA_PAGE, page == null ? "settings" : page);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
            Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        try {
            context.startActivity(intent);
        } catch (Exception e) {
            Toast.makeText(context, "Einstellungsfenster konnte nicht geöffnet werden: " +
                e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        buildUi();
        handlePage(getIntent() == null ? "settings" :
            getIntent().getStringExtra(EXTRA_PAGE));
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        handlePage(intent == null ? "settings" : intent.getStringExtra(EXTRA_PAGE));
    }

    private SharedPreferences prefs() {
        return getSharedPreferences(PREFS, MODE_PRIVATE);
    }

    private String profilePrefix() {
        String selectedTree = prefs().getString("model_tree_uri", "");
        return "skin_" + Integer.toHexString(selectedTree.hashCode()) + "_";
    }

    private String profileValue(String key, String fallback) {
        return prefs().getString(profilePrefix() + key, fallback);
    }

    private void buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(14), dp(20), dp(14));
        root.setBackgroundColor(Color.rgb(13, 20, 29));

        TextView title = new TextView(this);
        title.setText("NonUnity 3D MR – Einstellungen");
        title.setTextColor(Color.WHITE);
        title.setTextSize(22);
        title.setGravity(Gravity.CENTER_VERTICAL);
        root.addView(title, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView hint = new TextView(this);
        hint.setText("Die Werte werden lokal auf der Quest gespeichert. Der KI-Server sollte im selben WLAN erreichbar sein.");
        hint.setTextColor(Color.rgb(190, 207, 220));
        hint.setTextSize(13);
        hint.setPadding(0, dp(4), 0, dp(10));
        root.addView(hint, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(dp(4), dp(4), dp(4), dp(4));

        SharedPreferences p = prefs();
        String currentEndpoint = p.getString("ai_endpoint", "");
        String host = "";
        String port = "11434";
        try {
            URI uri = new URI(currentEndpoint);
            if (uri.getHost() != null) {
                host = uri.getHost();
                if (uri.getPort() > 0) port = Integer.toString(uri.getPort());
                else if ("https".equalsIgnoreCase(uri.getScheme())) port = "443";
            }
        } catch (Exception ignored) { }

        characterField = addField(form, "Skin-/Charaktername",
            "Name der Figur",
            profileValue("name", p.getString("model_folder_name", "Dein Charakter")),
            InputType.TYPE_CLASS_TEXT, 1);
        hostField = addField(form, "KI-Server IP / Hostname",
            "z. B. 192.168.2.165", host,
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI, 1);
        portField = addField(form, "KI-Server-Port",
            "Ollama: 11434 · LM Studio: 1234", port, InputType.TYPE_CLASS_NUMBER, 1);
        modelField = addField(form, "KI-Modell-ID",
            "z. B. qwen3.5:9b", profileValue("model", "qwen3.5:9b"),
            InputType.TYPE_CLASS_TEXT, 1);
        tokenField = addField(form, "Bearer-Token (optional)",
            "Nur falls dein lokaler Server einen Token verlangt",
            p.getString("ai_token", ""),
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD, 1);
        voiceField = addField(form, "Voice-/Whisper-Brücke auf dem PC (optional)",
            "z. B. http://192.168.2.50:8765",
            p.getString("voice_endpoint", ""),
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI, 1);
        personaField = addField(form, "Persönlichkeit / Systemprompt",
            "Wie soll sich diese Skin verhalten?",
            profileValue("persona", DEFAULT_PERSONA),
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE, 4);

        addButton(form, "Modelle vom Server laden", v -> loadModels());
        addButton(form, "Einstellungen speichern", v -> saveSettings());
        addButton(form, "Installierte Android-Apps anzeigen", v -> showAndroidAppLauncher());
        addButton(form, "Fenster schließen", v -> finish());

        scroll.addView(form);
        root.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.0f));
        setContentView(root);
    }

    private void handlePage(String page) {
        String route = page == null ? "settings" : page.toLowerCase(Locale.US);
        if ("apps".equals(route)) {
            getWindow().getDecorView().postDelayed(this::showAndroidAppLauncher, 250);
        } else if ("models".equals(route)) {
            getWindow().getDecorView().postDelayed(this::loadModels, 250);
        } else if ("server".equals(route)) {
            if (hostField != null) hostField.requestFocus();
        }
    }

    private EditText addField(LinearLayout parent, String label, String hint,
                              String value, int inputType, int minLines) {
        TextView title = new TextView(this);
        title.setText(label);
        title.setTextColor(Color.rgb(220, 232, 241));
        title.setTextSize(14);
        parent.addView(title, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        EditText input = new EditText(this);
        input.setHint(hint);
        input.setText(value == null ? "" : value);
        input.setTextColor(Color.WHITE);
        input.setHintTextColor(Color.GRAY);
        input.setInputType(inputType);
        input.setMinLines(minLines);
        input.setMaxLines(Math.max(minLines, 5));
        input.setSingleLine(minLines == 1);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.bottomMargin = dp(10);
        parent.addView(input, params);
        return input;
    }

    private void addButton(LinearLayout parent, String label,
                           android.view.View.OnClickListener listener) {
        Button button = new Button(this);
        button.setText(label);
        button.setAllCaps(false);
        button.setOnClickListener(listener);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(48));
        params.topMargin = dp(4);
        params.bottomMargin = dp(4);
        parent.addView(button, params);
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private String buildServerBaseUrl() throws Exception {
        String hostText = hostField.getText().toString().trim();
        if (hostText.isEmpty()) return "";
        URI parsed = new URI(hostText.contains("://") ? hostText : "http://" + hostText);
        String scheme = parsed.getScheme();
        String host = parsed.getHost();
        if (host == null || parsed.getRawUserInfo() != null ||
            parsed.getRawQuery() != null || parsed.getRawFragment() != null ||
            (parsed.getPath() != null && !parsed.getPath().isEmpty() &&
             !"/".equals(parsed.getPath())) ||
            (!"http".equalsIgnoreCase(scheme) && !"https".equalsIgnoreCase(scheme))) {
            throw new IllegalArgumentException("Bitte nur eine IP-Adresse oder einen Hostnamen ohne Pfad eingeben.");
        }

        String portText = portField.getText().toString().trim();
        int port = parsed.getPort();
        if (!portText.isEmpty()) {
            try { port = Integer.parseInt(portText); }
            catch (NumberFormatException e) {
                throw new IllegalArgumentException("Der Port muss eine Zahl zwischen 1 und 65535 sein.");
            }
        } else if (port < 1) {
            port = "https".equalsIgnoreCase(scheme) ? 443 : 1234;
        }
        if (port < 1 || port > 65535) {
            throw new IllegalArgumentException("Der Port muss zwischen 1 und 65535 liegen.");
        }
        if ("http".equalsIgnoreCase(scheme) && !isPrivateHost(host)) {
            throw new IllegalArgumentException("Unverschlüsseltes HTTP ist nur für lokale IPs und lokale Hostnamen erlaubt.");
        }

        String formattedHost = host;
        if (formattedHost.indexOf(':') >= 0 &&
            !(formattedHost.startsWith("[") && formattedHost.endsWith("]"))) {
            formattedHost = "[" + formattedHost + "]";
        }
        return scheme.toLowerCase(Locale.US) + "://" + formattedHost + ":" + port;
    }

    private static boolean isPrivateHost(String host) {
        String value = host.toLowerCase(Locale.US);
        if (value.equals("localhost") || value.endsWith(".local") ||
            value.endsWith(".lan")) return true;
        String[] parts = value.split("\\.");
        if (parts.length != 4) return false;
        try {
            int a = Integer.parseInt(parts[0]);
            int b = Integer.parseInt(parts[1]);
            int c = Integer.parseInt(parts[2]);
            int d = Integer.parseInt(parts[3]);
            if (a < 0 || a > 255 || b < 0 || b > 255 ||
                c < 0 || c > 255 || d < 0 || d > 255) return false;
            return a == 10 || a == 127 || (a == 192 && b == 168) ||
                (a == 172 && b >= 16 && b <= 31) ||
                (a == 169 && b == 254);
        } catch (NumberFormatException e) {
            return false;
        }
    }

    private String normalizeVoiceEndpoint(String raw) throws Exception {
        String value = raw == null ? "" : raw.trim().replaceAll("/+$", "");
        if (value.isEmpty()) return "";
        URI uri = new URI(value);
        String scheme = uri.getScheme();
        if (uri.getHost() == null || uri.getRawUserInfo() != null ||
            uri.getRawQuery() != null || uri.getRawFragment() != null ||
            (!"http".equalsIgnoreCase(scheme) && !"https".equalsIgnoreCase(scheme))) {
            throw new IllegalArgumentException("Nutze eine gültige Voice-Brücken-Adresse, z. B. http://192.168.2.50:8765.");
        }
        return value;
    }

    private void saveSettings() {
        try {
            String serverBase = buildServerBaseUrl();
            String voiceEndpoint = normalizeVoiceEndpoint(
                voiceField.getText().toString());
            String model = modelField.getText().toString().trim();
            if (model.isEmpty()) {
                modelField.setError("Bitte eine Modell-ID eintragen.");
                return;
            }
            if (serverBase.isEmpty() && voiceEndpoint.isEmpty()) {
                hostField.setError("Bitte eine KI-Serveradresse oder eine Voice-Brücke eintragen.");
                return;
            }

            prefs().edit()
                .putString("ai_endpoint", serverBase)
                .putString("voice_endpoint", voiceEndpoint)
                .putString("ai_token", tokenField.getText().toString().trim())
                .putString(profilePrefix() + "name", characterField.getText().toString().trim())
                .putString(profilePrefix() + "model", model)
                .putString(profilePrefix() + "persona", personaField.getText().toString().trim())
                .apply();
            Toast.makeText(this, "Einstellungen wurden lokal gespeichert.",
                Toast.LENGTH_LONG).show();
        } catch (Exception e) {
            showMessage("Einstellungen konnten nicht gespeichert werden", e.getMessage());
        }
    }

    private void loadModels() {
        final String base;
        try {
            base = buildServerBaseUrl();
        } catch (Exception e) {
            showMessage("Serveradresse ungültig", e.getMessage());
            return;
        }
        if (base.isEmpty()) {
            showMessage("KI-Server fehlt", "Trage zuerst IP und Port des lokalen KI-Servers ein.");
            return;
        }

        final String token = tokenField.getText().toString().trim();
        ProgressDialog progress = new ProgressDialog(this);
        progress.setMessage("Verfügbare KI-Modelle werden geladen …");
        progress.setIndeterminate(true);
        progress.setCancelable(true);
        progress.show();

        new Thread(() -> {
            try {
                ArrayList<String> models = fetchAvailableModels(base, token);
                runOnUiThread(() -> {
                    if (progress.isShowing()) progress.dismiss();
                    if (isFinishing() || isDestroyed()) return;
                    if (models.isEmpty()) {
                        showMessage("Keine Modelle gefunden",
                            "Der Server hat unter /v1/models keine Modell-IDs zurückgegeben.");
                        return;
                    }
                    String selected = modelField.getText().toString().trim();
                    int selectedIndex = models.indexOf(selected);
                    String[] choices = models.toArray(new String[0]);
                    new AlertDialog.Builder(this)
                        .setTitle("KI-Modell auswählen")
                        .setSingleChoiceItems(choices, selectedIndex, (dialog, which) -> {
                            String selectedModel = choices[which];
                            modelField.setText(selectedModel);
                            prefs().edit()
                                .putString(profilePrefix() + "model", selectedModel)
                                .apply();
                            Toast.makeText(this, "KI-Modell gespeichert: " + selectedModel,
                                Toast.LENGTH_SHORT).show();
                            dialog.dismiss();
                        })
                        .setNegativeButton("Schließen", null)
                        .show();
                });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    if (progress.isShowing()) progress.dismiss();
                    if (isFinishing() || isDestroyed()) return;
                    showMessage("Modellliste konnte nicht geladen werden", e.getMessage());
                });
            }
        }, "settings-model-loader").start();
    }

    private ArrayList<String> fetchAvailableModels(String base, String token) throws Exception {
        String normalizedBase = base.replaceAll("/+$", "");
        String openAiModelsUrl = normalizedBase.endsWith("/v1")
            ? normalizedBase + "/models"
            : normalizedBase + "/v1/models";

        ArrayList<String> errors = new ArrayList<>();
        ArrayList<String> urls = new ArrayList<>();
        urls.add(openAiModelsUrl);

        // Ollama's native API uses /api/tags, not /v1/models.
        // Keep the OpenAI-compatible endpoint first for LM Studio and similar servers.
        String ollamaBase = normalizedBase.endsWith("/v1")
            ? normalizedBase.substring(0, normalizedBase.length() - 3)
            : normalizedBase;
        urls.add(ollamaBase + "/api/tags");

        for (String modelsUrl : urls) {
            HttpURLConnection connection = null;
            try {
                connection = (HttpURLConnection)new URL(modelsUrl).openConnection();
                connection.setInstanceFollowRedirects(false);
                connection.setRequestMethod("GET");
                connection.setConnectTimeout(6000);
                connection.setReadTimeout(12000);
                connection.setUseCaches(false);
                connection.setRequestProperty("Accept", "application/json");
                if (!token.isEmpty()) {
                    connection.setRequestProperty("Authorization", "Bearer " + token);
                }

                int status = connection.getResponseCode();
                InputStream responseStream = status >= 200 && status < 300
                    ? connection.getInputStream() : connection.getErrorStream();
                String responseText = readResponse(responseStream);
                if (status < 200 || status >= 300) {
                    throw new IOException("HTTP " + status +
                        (responseText.isEmpty() ? "" : ": " + responseText));
                }

                JSONObject response = new JSONObject(responseText);
                ArrayList<String> models = parseModelIds(response);
                if (!models.isEmpty()) return models;

                errors.add(modelsUrl + ": Antwort war gültiges JSON, enthielt aber keine Modell-IDs.");
            } catch (Exception e) {
                String detail = e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage();
                errors.add(modelsUrl + ": " + detail);
            } finally {
                if (connection != null) connection.disconnect();
            }
        }

        StringBuilder message = new StringBuilder(
            "Es wurde keine Modellliste gefunden. Geprüft wurden sowohl die OpenAI-kompatible API " +
            "(/v1/models) als auch die native Ollama-API (/api/tags).\n\n");
        for (String error : errors) message.append("• ").append(error).append("\n");
        message.append("\nPrüfe, ob die IP-Adresse stimmt, Ollama/LM Studio läuft und der Server " +
            "Verbindungen aus deinem WLAN akzeptiert.");
        throw new IOException(message.toString());
    }

    private static ArrayList<String> parseModelIds(JSONObject response) {
        ArrayList<String> models = new ArrayList<>();

        JSONArray data = response.optJSONArray("data");
        if (data != null) {
            for (int i = 0; i < data.length(); i++) {
                JSONObject item = data.optJSONObject(i);
                String id = item == null ? "" : item.optString("id", "").trim();
                if (!id.isEmpty() && !models.contains(id)) models.add(id);
            }
        }

        JSONArray ollamaModels = response.optJSONArray("models");
        if (ollamaModels != null) {
            for (int i = 0; i < ollamaModels.length(); i++) {
                JSONObject item = ollamaModels.optJSONObject(i);
                String id = item == null ? "" :
                    item.optString("name", item.optString("model", "")).trim();
                if (!id.isEmpty() && !models.contains(id)) models.add(id);
            }
        }

        return models;
    }

    private static String readResponse(InputStream stream) throws IOException {
        if (stream == null) return "";
        StringBuilder builder = new StringBuilder();
        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(stream, StandardCharsets.UTF_8))) {
            char[] buffer = new char[4096];
            int count;
            while ((count = reader.read(buffer)) != -1) {
                builder.append(buffer, 0, count);
                if (builder.length() > 1024 * 1024) {
                    throw new IOException("Antwort vom KI-Server ist größer als 1 MB.");
                }
            }
        }
        return builder.toString();
    }

    private void showAndroidAppLauncher() {
        Intent query = new Intent(Intent.ACTION_MAIN);
        query.addCategory(Intent.CATEGORY_LAUNCHER);
        ArrayList<LaunchableApp> apps = new ArrayList<>();
        Set<String> seen = new HashSet<>();
        PackageManager manager = getPackageManager();
        for (ResolveInfo info : manager.queryIntentActivities(query, 0)) {
            if (info == null || info.activityInfo == null) continue;
            String packageName = info.activityInfo.packageName;
            String className = info.activityInfo.name;
            if (packageName == null || className == null ||
                getPackageName().equals(packageName)) continue;
            String key = packageName + "/" + className;
            if (!seen.add(key)) continue;
            CharSequence name = info.loadLabel(manager);
            apps.add(new LaunchableApp(name == null ? packageName : name.toString(),
                packageName, className));
        }
        apps.sort((a, b) -> String.CASE_INSENSITIVE_ORDER.compare(a.label, b.label));

        if (apps.isEmpty()) {
            showMessage("Keine Android-Apps gefunden",
                "Horizon OS hat dieser App keine startbaren Android-Apps gemeldet.");
            return;
        }
        String[] labels = new String[apps.size()];
        for (int i = 0; i < apps.size(); i++) labels[i] = apps.get(i).label;
        new AlertDialog.Builder(this)
            .setTitle("Android-App als Fenster öffnen")
            .setItems(labels, (dialog, which) -> confirmLaunchAndroidApp(apps.get(which)))
            .setNegativeButton("Schließen", null)
            .show();
    }

    private void confirmLaunchAndroidApp(LaunchableApp app) {
        new AlertDialog.Builder(this)
            .setTitle("Android-App öffnen?")
            .setMessage(app.label + "\n" + app.packageName +
                "\n\nDie App wird als separates Horizon-OS-Fenster angefragt.")
            .setPositiveButton("Öffnen", (dialog, which) -> launchAndroidApp(app))
            .setNegativeButton("Abbrechen", null)
            .show();
    }

    private void launchAndroidApp(LaunchableApp app) {
        Intent launch = new Intent(Intent.ACTION_MAIN);
        launch.addCategory(Intent.CATEGORY_LAUNCHER);
        launch.setComponent(new ComponentName(app.packageName, app.className));
        launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            startActivity(launch);
        } catch (Exception e) {
            showMessage("Android-App konnte nicht geöffnet werden", e.getMessage());
        }
    }

    private void showMessage(String title, String message) {
        new AlertDialog.Builder(this)
            .setTitle(title)
            .setMessage(message == null ? "Unbekannter Fehler" : message)
            .setPositiveButton("OK", null)
            .show();
    }
}
