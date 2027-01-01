package com.unitedone;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * UnitedOne Android overlay — the Android counterpart of ios/UnitedOneUI.mm.
 * Adds a draggable round "U1" button and a dark five-tab panel (Home, Scripts,
 * Hub, Console, Settings) on top of Roblox's activity window, so touches that
 * do not land on our controls keep going to the game.
 */
public final class UnitedOneOverlay {
    private static final int COLOR_BG = 0xF20E1015;
    private static final int COLOR_CARD = 0xFF171B24;
    private static final int COLOR_CARD_ALT = 0xFF1D2230;
    private static final int COLOR_STROKE = 0xFF2A3040;
    private static final int COLOR_ACCENT = 0xFF5B7CFA;
    private static final int COLOR_TEXT = 0xFFF2F4F8;
    private static final int COLOR_SUB = 0xFF8B93A7;
    private static final int COLOR_GREEN = 0xFF3DDC84;
    private static final int COLOR_AMBER = 0xFFFFB020;

    private static Context context;
    private static Activity activity;
    private static FrameLayout root;
    private static FrameLayout fab;
    private static LinearLayout panel;
    private static LinearLayout contentArea;
    private static View[] tabViews = new View[5];
    private static Button[] tabButtons = new Button[5];
    private static TextView statusDot;
    private static TextView statusText;
    private static TextView executorValue;
    private static TextView placeValue;
    private static TextView identityValue;
    private static TextView offsetsValue;
    private static TextView consoleView;
    private static EditText hubSearch;
    private static TextView hubStatus;
    private static LinearLayout hubResults;
    private static LinearLayout scriptList;
    private static View editorView;
    private static EditText editorName;
    private static EditText editorCode;
    private static TextView editorHint;
    private static Switch autoAttachSwitch;
    private static int activeTab = 0;
    private static boolean panelVisible = false;
    private static boolean attaching = false;
    private static boolean showFab = true;
    private static boolean started = false;
    private static DrawView drawView;
    private static SharedPreferences prefs;
    private static final Handler handler = new Handler(Looper.getMainLooper());
    private static final ExecutorService executor = Executors.newSingleThreadExecutor();

    // Hub state
    private static final List<JSONObject> hubItems = new ArrayList<>();
    private static String hubProvider = "ScriptBlox";
    private static String hubQuery = "";
    private static int hubPage = 1;
    private static boolean hubLoading = false;
    private static boolean hubLoadedOnce = false;

    private UnitedOneOverlay() {}

    static int dp(float value) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value,
                context.getResources().getDisplayMetrics());
    }

    static GradientDrawable rounded(int color, float radiusDp) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setColor(color);
        drawable.setCornerRadius(dp(radiusDp));
        return drawable;
    }

    static GradientDrawable roundedStroke(int color, float radiusDp, int strokeColor) {
        GradientDrawable drawable = rounded(color, radiusDp);
        drawable.setStroke(Math.max(1, dp(0.5f)), strokeColor);
        return drawable;
    }

    static TextView label(String text, float sizeSp, int color, boolean bold) {
        TextView view = new TextView(context);
        view.setText(text);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, sizeSp);
        view.setTextColor(color);
        if (bold) view.setTypeface(Typeface.DEFAULT_BOLD);
        return view;
    }

    static Button button(String text, int bg, int fg, float sizeSp) {
        Button button = new Button(context);
        button.setText(text);
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, sizeSp);
        button.setTextColor(fg);
        button.setBackground(rounded(bg, 10));
        button.setAllCaps(false);
        button.setPadding(dp(8), 0, dp(8), 0);
        return button;
    }

    // --- lifecycle -------------------------------------------------------------

    public static void start(Context appContext) {
        if (started) return;
        started = true;
        context = appContext;
        prefs = context.getSharedPreferences("unitedone", Context.MODE_PRIVATE);
        handler.post(new Runnable() {
            @Override public void run() {
                buildUi();
                attachToWindow();
                handler.postDelayed(tick, 1000);
            }
        });
    }

    static void attachToWindow() {
        Activity current = UnitedOneBridge.currentActivity();
        if (current == null) return;
        activity = current;
        View decor = activity.getWindow() != null ? activity.getWindow().getDecorView() : null;
        if (decor == null || root == null) return;
        if (root.getParent() == decor) {
            root.bringToFront();
            return;
        }
        if (root.getParent() instanceof ViewGroup) {
            ((ViewGroup) root.getParent()).removeView(root);
        }
        ViewGroup group = decor instanceof ViewGroup ? (ViewGroup) decor : null;
        if (group == null) return;
        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        group.addView(root, params);
    }

    static final Runnable tick = new Runnable() {
        @Override public void run() {
            try {
                attachToWindow();
                refreshStatus();
                autoAttachIfNeeded();
            } catch (Throwable ignored) {
            }
            handler.postDelayed(this, 1000);
        }
    };

    static void autoAttachIfNeeded() {
        if (attaching) return;
        if (UnitedOneBridge.nativeIsAttached() != 0) return;
        if (!prefs.getBoolean("auto_attach", true)) return;
        attaching = true;
        executor.execute(new Runnable() {
            @Override public void run() {
                final String error = UnitedOneBridge.nativeAttach();
                handler.post(new Runnable() {
                    @Override public void run() {
                        attaching = false;
                        if (error == null) {
                            appendLocalLine("attached automatically");
                            refreshStatus();
                        }
                    }
                });
            }
        });
    }

    // --- UI construction --------------------------------------------------------

    static void buildUi() {
        root = new FrameLayout(context);
        root.setLayoutParams(new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        drawView = new DrawView(context);
        root.addView(drawView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        fab = new FrameLayout(context);
        GradientDrawable fabBg = new GradientDrawable();
        fabBg.setShape(GradientDrawable.OVAL);
        fabBg.setColor(0xF512151D);
        fabBg.setStroke(dp(2), COLOR_ACCENT);
        fab.setBackground(fabBg);
        TextView fabText = label("U1", 18, COLOR_TEXT, true);
        fabText.setGravity(Gravity.CENTER);
        fab.addView(fabText, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        FrameLayout.LayoutParams fabParams = new FrameLayout.LayoutParams(dp(56), dp(56));
        fabParams.leftMargin = prefs.getInt("fab_x", Math.max(0, context.getResources().getDisplayMetrics().widthPixels - dp(74)));
        fabParams.topMargin = prefs.getInt("fab_y", dp(220));
        root.addView(fab, fabParams);
        fab.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { togglePanel(); }
        });
        fab.setOnTouchListener(new View.OnTouchListener() {
            float downX, downY;
            int startX, startY;
            boolean moved;
            @Override public boolean onTouch(View v, MotionEvent event) {
                FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) v.getLayoutParams();
                switch (event.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        downX = event.getRawX();
                        downY = event.getRawY();
                        startX = lp.leftMargin;
                        startY = lp.topMargin;
                        moved = false;
                        return false;
                    case MotionEvent.ACTION_MOVE:
                        float dx = event.getRawX() - downX;
                        float dy = event.getRawY() - downY;
                        if (Math.abs(dx) > dp(6) || Math.abs(dy) > dp(6)) moved = true;
                        if (moved) {
                            lp.leftMargin = Math.max(0, startX + (int) dx);
                            lp.topMargin = Math.max(0, startY + (int) dy);
                            v.setLayoutParams(lp);
                            return true;
                        }
                        return false;
                    case MotionEvent.ACTION_UP:
                    case MotionEvent.ACTION_CANCEL:
                        if (moved) {
                            prefs.edit().putInt("fab_x", lp.leftMargin).putInt("fab_y", lp.topMargin).apply();
                            return true;
                        }
                        return false;
                }
                return false;
            }
        });
        showFab = prefs.getBoolean("show_fab", true);
        fab.setVisibility(showFab ? View.VISIBLE : View.GONE);

        buildPanel();
        panel.setVisibility(View.GONE);
        FrameLayout.LayoutParams panelParams = new FrameLayout.LayoutParams(
                Math.min(dp(400), context.getResources().getDisplayMetrics().widthPixels - dp(16)),
                ViewGroup.LayoutParams.WRAP_CONTENT);
        panelParams.gravity = Gravity.CENTER;
        root.addView(panel, panelParams);
    }

    static void buildPanel() {
        panel = new LinearLayout(context);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackground(rounded(0xFA0E1015, 22));
        panel.setPadding(dp(12), dp(10), dp(12), dp(10));

        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout titleBox = new LinearLayout(context);
        titleBox.setOrientation(LinearLayout.VERTICAL);
        TextView title = label("UnitedOne", 20, COLOR_TEXT, true);
        TextView subtitle = label("Android · Roblox 2.751.1608", 11, COLOR_SUB, false);
        titleBox.addView(title);
        titleBox.addView(subtitle);
        header.addView(titleBox, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        statusDot = label("●", 12, COLOR_AMBER, true);
        header.addView(statusDot);
        statusText = label("waiting", 11, COLOR_SUB, true);
        statusText.setPadding(dp(4), 0, dp(8), 0);
        header.addView(statusText);
        Button close = button("✕", COLOR_CARD, COLOR_SUB, 13);
        close.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { togglePanel(); }
        });
        header.addView(close, new LinearLayout.LayoutParams(dp(34), dp(34)));
        panel.addView(header);

        LinearLayout tabs = new LinearLayout(context);
        tabs.setOrientation(LinearLayout.HORIZONTAL);
        tabs.setBackground(rounded(COLOR_CARD, 12));
        tabs.setPadding(dp(2), dp(2), dp(2), dp(2));
        String[] titles = {"Home", "Scripts", "Hub", "Console", "Settings"};
        for (int i = 0; i < titles.length; ++i) {
            final int index = i;
            Button tab = button(titles[i], Color.TRANSPARENT, COLOR_SUB, 12);
            tab.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { showTab(index); }
            });
            tabs.addView(tab, new LinearLayout.LayoutParams(0, dp(34), 1));
            tabButtons[i] = tab;
        }
        LinearLayout.LayoutParams tabsParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tabsParams.topMargin = dp(8);
        panel.addView(tabs, tabsParams);

        contentArea = new LinearLayout(context);
        contentArea.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams contentParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(430));
        contentParams.topMargin = dp(8);
        panel.addView(contentArea, contentParams);

        tabViews[0] = buildHome();
        tabViews[1] = buildScripts();
        tabViews[2] = buildHub();
        tabViews[3] = buildConsole();
        tabViews[4] = buildSettings();
        for (View view : tabViews) {
            contentArea.addView(view, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        }
        showTab(0);
    }

    static ScrollView scrollWrap(LinearLayout inner) {
        ScrollView scroll = new ScrollView(context);
        scroll.addView(inner, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return scroll;
    }

    static LinearLayout row(String key, TextView[] valueOut) {
        LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding(dp(10), dp(8), dp(10), dp(8));
        TextView keyView = label(key, 13, COLOR_SUB, false);
        row.addView(keyView, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        TextView value = label("—", 13, COLOR_TEXT, true);
        value.setGravity(Gravity.END);
        row.addView(value);
        if (valueOut != null) valueOut[0] = value;
        return row;
    }

    static View buildHome() {
        LinearLayout box = new LinearLayout(context);
        box.setOrientation(LinearLayout.VERTICAL);

        LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(roundedStroke(COLOR_CARD, 14, COLOR_STROKE));
        card.setPadding(dp(4), dp(4), dp(4), dp(4));
        TextView[] holder = new TextView[1];
        card.addView(row("Roblox", null));
        card.addView(row("Executor", holder));
        executorValue = holder[0];
        card.addView(row("Place", holder));
        placeValue = holder[0];
        card.addView(row("Identity", holder));
        identityValue = holder[0];
        card.addView(row("Offsets", holder));
        offsetsValue = holder[0];
        box.addView(card);

        Button attach = button("Attach now", COLOR_ACCENT, Color.WHITE, 14);
        attach.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                executor.execute(new Runnable() {
                    @Override public void run() {
                        final String error = UnitedOneBridge.nativeAttach();
                        handler.post(new Runnable() {
                            @Override public void run() {
                                appendLocalLine(error == null ? "attached" : "attach failed: " + error);
                                refreshStatus();
                            }
                        });
                    }
                });
            }
        });
        LinearLayout.LayoutParams full = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(42));
        full.topMargin = dp(10);
        box.addView(attach, full);

        Button clipboard = button("Run from clipboard", COLOR_CARD, COLOR_TEXT, 14);
        clipboard.setBackground(roundedStroke(COLOR_CARD, 10, COLOR_STROKE));
        clipboard.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { runClipboard(); }
        });
        LinearLayout.LayoutParams second = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(42));
        second.topMargin = dp(8);
        box.addView(clipboard, second);

        Button link = button("Copy console link", COLOR_CARD, COLOR_TEXT, 14);
        link.setBackground(roundedStroke(COLOR_CARD, 10, COLOR_STROKE));
        link.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                UnitedOneBridge.setClipboard("http://127.0.0.1:" + UnitedOneBridge.DEFAULT_PORT + "/");
                appendLocalLine("copied console link");
            }
        });
        LinearLayout.LayoutParams third = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(42));
        third.topMargin = dp(8);
        box.addView(link, third);

        TextView foot = label("Join any game — UnitedOne attaches automatically.", 11.5f, COLOR_SUB, false);
        foot.setPadding(0, dp(10), 0, 0);
        box.addView(foot);
        return scrollWrap(box);
    }

    static View buildScripts() {
        LinearLayout box = new LinearLayout(context);
        box.setOrientation(LinearLayout.VERTICAL);
        Button create = button("+ New script", COLOR_ACCENT, Color.WHITE, 13);
        create.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { openEditor("newscript.lua", "-- UnitedOne script\nprint(\"hello from UnitedOne\")\n", true); }
        });
        box.addView(create, new LinearLayout.LayoutParams(dp(130), dp(36)));
        scriptList = new LinearLayout(context);
        scriptList.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams listParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        listParams.topMargin = dp(8);
        box.addView(scriptList, listParams);
        return scrollWrap(box);
    }

    static View buildHub() {
        LinearLayout box = new LinearLayout(context);
        box.setOrientation(LinearLayout.VERTICAL);

        LinearLayout searchRow = new LinearLayout(context);
        searchRow.setOrientation(LinearLayout.HORIZONTAL);
        hubSearch = new EditText(context);
        hubSearch.setHint("Search a game (blank = trending)");
        hubSearch.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        hubSearch.setTextColor(COLOR_TEXT);
        hubSearch.setHintTextColor(COLOR_SUB);
        hubSearch.setSingleLine(true);
        hubSearch.setBackground(roundedStroke(COLOR_CARD, 10, COLOR_STROKE));
        hubSearch.setPadding(dp(8), dp(4), dp(8), dp(4));
        searchRow.addView(hubSearch, new LinearLayout.LayoutParams(0, dp(38), 1));
        Button search = button("Search", COLOR_ACCENT, Color.WHITE, 13);
        search.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { hubSearchTapped(); }
        });
        LinearLayout.LayoutParams searchParams = new LinearLayout.LayoutParams(dp(76), dp(38));
        searchParams.leftMargin = dp(6);
        searchRow.addView(search, searchParams);
        box.addView(searchRow);

        LinearLayout sources = new LinearLayout(context);
        sources.setOrientation(LinearLayout.HORIZONTAL);
        sources.setBackground(rounded(COLOR_CARD, 12));
        sources.setPadding(dp(2), dp(2), dp(2), dp(2));
        final Button scriptblox = button("ScriptBlox", COLOR_ACCENT, Color.WHITE, 12);
        final Button rscripts = button("RScripts", Color.TRANSPARENT, COLOR_SUB, 12);
        scriptblox.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                hubProvider = "ScriptBlox";
                scriptblox.setBackground(rounded(COLOR_ACCENT, 10));
                scriptblox.setTextColor(Color.WHITE);
                rscripts.setBackgroundColor(Color.TRANSPARENT);
                rscripts.setTextColor(COLOR_SUB);
                hubSearchTapped();
            }
        });
        rscripts.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                hubProvider = "RScripts";
                rscripts.setBackground(rounded(COLOR_ACCENT, 10));
                rscripts.setTextColor(Color.WHITE);
                scriptblox.setBackgroundColor(Color.TRANSPARENT);
                scriptblox.setTextColor(COLOR_SUB);
                hubSearchTapped();
            }
        });
        sources.addView(scriptblox, new LinearLayout.LayoutParams(0, dp(32), 1));
        sources.addView(rscripts, new LinearLayout.LayoutParams(0, dp(32), 1));
        LinearLayout.LayoutParams sourceParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sourceParams.topMargin = dp(8);
        box.addView(sources, sourceParams);

        hubStatus = label("Loading trending scripts…", 11, COLOR_SUB, false);
        hubStatus.setPadding(0, dp(6), 0, dp(4));
        box.addView(hubStatus);

        hubResults = new LinearLayout(context);
        hubResults.setOrientation(LinearLayout.VERTICAL);
        box.addView(hubResults, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return scrollWrap(box);
    }

    static View buildConsole() {
        LinearLayout box = new LinearLayout(context);
        box.setOrientation(LinearLayout.VERTICAL);
        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        TextView title = label("Output", 13, COLOR_SUB, true);
        header.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        Button clear = button("Clear", COLOR_CARD, COLOR_SUB, 12);
        clear.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                try {
                    FileOutputStream out = new FileOutputStream(new File(dataDir(), "console.log"));
                    out.close();
                } catch (Throwable ignored) {
                }
                refreshConsole();
            }
        });
        header.addView(clear, new LinearLayout.LayoutParams(dp(66), dp(28)));
        box.addView(header);

        consoleView = label("", 11, COLOR_TEXT, false);
        consoleView.setTypeface(Typeface.MONOSPACE);
        consoleView.setBackground(roundedStroke(COLOR_CARD, 12, COLOR_STROKE));
        consoleView.setPadding(dp(8), dp(8), dp(8), dp(8));
        LinearLayout.LayoutParams consoleParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(340));
        consoleParams.topMargin = dp(6);
        box.addView(consoleView, consoleParams);
        return scrollWrap(box);
    }

    static View buildSettings() {
        LinearLayout box = new LinearLayout(context);
        box.setOrientation(LinearLayout.VERTICAL);
        LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(roundedStroke(COLOR_CARD, 14, COLOR_STROKE));
        card.setPadding(dp(12), dp(10), dp(12), dp(10));

        card.addView(label("Thread identity", 13, COLOR_SUB, false));
        LinearLayout identityRow = new LinearLayout(context);
        identityRow.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 2; i <= 8; ++i) {
            final int identity = i;
            Button choice = button(String.valueOf(i), i == 8 ? COLOR_ACCENT : COLOR_CARD_ALT,
                    i == 8 ? Color.WHITE : COLOR_TEXT, 13);
            choice.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    UnitedOneBridge.nativeSetIdentity(identity);
                    appendLocalLine("thread identity set to " + identity);
                    refreshStatus();
                }
            });
            identityRow.addView(choice, new LinearLayout.LayoutParams(0, dp(34), 1));
        }
        LinearLayout.LayoutParams idParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        idParams.topMargin = dp(6);
        card.addView(identityRow, idParams);

        LinearLayout autoRow = new LinearLayout(context);
        autoRow.setOrientation(LinearLayout.HORIZONTAL);
        autoRow.setGravity(Gravity.CENTER_VERTICAL);
        autoRow.setPadding(0, dp(10), 0, 0);
        autoRow.addView(label("Attach automatically", 13, COLOR_SUB, false),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        autoAttachSwitch = new Switch(context);
        autoAttachSwitch.setChecked(prefs.getBoolean("auto_attach", true));
        autoAttachSwitch.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(android.widget.CompoundButton buttonView, boolean isChecked) {
                prefs.edit().putBoolean("auto_attach", isChecked).apply();
            }
        });
        autoRow.addView(autoAttachSwitch);
        card.addView(autoRow);

        LinearLayout fabRow = new LinearLayout(context);
        fabRow.setOrientation(LinearLayout.HORIZONTAL);
        fabRow.setGravity(Gravity.CENTER_VERTICAL);
        fabRow.setPadding(0, dp(8), 0, 0);
        fabRow.addView(label("Show floating button", 13, COLOR_SUB, false),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        Switch fabSwitch = new Switch(context);
        fabSwitch.setChecked(showFab);
        fabSwitch.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(android.widget.CompoundButton buttonView, boolean isChecked) {
                showFab = isChecked;
                prefs.edit().putBoolean("show_fab", isChecked).apply();
                if (fab != null) fab.setVisibility(isChecked && !panelVisible ? View.VISIBLE : View.GONE);
            }
        });
        fabRow.addView(fabSwitch);
        card.addView(fabRow);
        box.addView(card);

        TextView about = label("UnitedOne 1.0 · Android\nRoblox 2.751.1608 · bundled offsets\nConsole: http://127.0.0.1:"
                + UnitedOneBridge.DEFAULT_PORT + "/", 11.5f, COLOR_SUB, false);
        about.setPadding(0, dp(10), 0, 0);
        box.addView(about);
        return scrollWrap(box);
    }

    // --- editor -----------------------------------------------------------------

    static void openEditor(String name, String code, boolean isNew) {
        if (editorView == null) {
            LinearLayout box = new LinearLayout(context);
            box.setOrientation(LinearLayout.VERTICAL);
            box.setBackground(rounded(0xFA0E1015, 22));
            box.setPadding(dp(12), dp(10), dp(12), dp(10));
            LinearLayout top = new LinearLayout(context);
            top.setOrientation(LinearLayout.HORIZONTAL);
            top.setGravity(Gravity.CENTER_VERTICAL);
            Button back = button("‹ Back", COLOR_CARD, COLOR_TEXT, 13);
            back.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { closeEditor(); }
            });
            top.addView(back, new LinearLayout.LayoutParams(dp(62), dp(30)));
            editorHint = label("", 11, COLOR_SUB, false);
            editorHint.setPadding(dp(8), 0, 0, 0);
            top.addView(editorHint, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            box.addView(top);

            editorName = new EditText(context);
            editorName.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            editorName.setTextColor(COLOR_TEXT);
            editorName.setSingleLine(true);
            editorName.setBackground(roundedStroke(COLOR_CARD, 8, COLOR_STROKE));
            editorName.setPadding(dp(8), dp(4), dp(8), dp(4));
            LinearLayout.LayoutParams nameParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, dp(38));
            nameParams.topMargin = dp(6);
            box.addView(editorName, nameParams);

            editorCode = new EditText(context);
            editorCode.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            editorCode.setTextColor(COLOR_TEXT);
            editorCode.setTypeface(Typeface.MONOSPACE);
            editorCode.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE
                    | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            editorCode.setGravity(Gravity.TOP | Gravity.START);
            editorCode.setBackground(roundedStroke(COLOR_CARD, 10, COLOR_STROKE));
            editorCode.setPadding(dp(8), dp(8), dp(8), dp(8));
            LinearLayout.LayoutParams codeParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, dp(300));
            codeParams.topMargin = dp(6);
            box.addView(editorCode, codeParams);

            LinearLayout buttons = new LinearLayout(context);
            buttons.setOrientation(LinearLayout.HORIZONTAL);
            Button save = button("Save", COLOR_CARD_ALT, COLOR_TEXT, 14);
            save.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { saveEditor(false); }
            });
            Button run = button("Save & Run", COLOR_ACCENT, Color.WHITE, 14);
            run.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { saveEditor(true); }
            });
            buttons.addView(save, new LinearLayout.LayoutParams(dp(84), dp(38)));
            LinearLayout.LayoutParams runParams = new LinearLayout.LayoutParams(0, dp(38), 1);
            runParams.leftMargin = dp(8);
            buttons.addView(run, runParams);
            LinearLayout.LayoutParams buttonsParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            buttonsParams.topMargin = dp(8);
            box.addView(buttons, buttonsParams);
            editorView = box;
        }
        editorName.setText(name);
        editorCode.setText(code);
        editorHint.setText(isNew ? "Write a script, then Save & Run." : "Edit the script, then Save & Run.");
        if (editorView.getParent() == null) {
            root.addView(editorView, new FrameLayout.LayoutParams(
                    panel.getWidth() > 0 ? panel.getWidth() : Math.min(dp(400),
                            context.getResources().getDisplayMetrics().widthPixels - dp(16)),
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            ((FrameLayout.LayoutParams) editorView.getLayoutParams()).gravity = Gravity.CENTER;
        }
        editorView.setVisibility(View.VISIBLE);
        editorView.bringToFront();
    }

    static void closeEditor() {
        if (editorView != null) editorView.setVisibility(View.GONE);
        reloadScripts();
    }

    static String normalizedName(String input) {
        String name = input == null ? "" : input.trim();
        if (name.isEmpty()) name = "script";
        if (!name.toLowerCase().endsWith(".lua") && !name.toLowerCase().endsWith(".txt")) name += ".lua";
        return name.replaceAll("[/\\\\:]", "_");
    }

    static void saveEditor(final boolean run) {
        final String name = normalizedName(editorName.getText().toString());
        final String code = editorCode.getText().toString();
        executor.execute(new Runnable() {
            @Override public void run() {
                final String error = UnitedOneBridge.nativeWriteFile(name, code);
                handler.post(new Runnable() {
                    @Override public void run() {
                        if (error != null) {
                            appendLocalLine("save failed: " + error);
                            return;
                        }
                        appendLocalLine("saved " + name);
                        if (run) {
                            closeEditor();
                            showTab(3);
                            runScript(name, code);
                        } else {
                            closeEditor();
                        }
                    }
                });
            }
        });
    }

    static void runScript(final String name, final String code) {
        appendLocalLine("running " + name);
        executor.execute(new Runnable() {
            @Override public void run() {
                final String message = UnitedOneBridge.nativeExecute(code, "=" + name);
                handler.post(new Runnable() {
                    @Override public void run() {
                        if (message == null) appendLocalLine(name + " finished");
                        else appendLocalLine(name + " finished: " + message);
                    }
                });
            }
        });
    }

    static void runClipboard() {
        String text = UnitedOneBridge.getClipboard();
        if (text == null || text.isEmpty()) {
            appendLocalLine("clipboard is empty");
            return;
        }
        showTab(3);
        runScript("clipboard", text);
    }

    // --- tabs ---------------------------------------------------------------------

    static void showTab(int index) {
        activeTab = index;
        for (int i = 0; i < tabViews.length; ++i) {
            if (tabViews[i] == null) continue;
            tabViews[i].setVisibility(i == index ? View.VISIBLE : View.GONE);
            if (tabButtons[i] != null) {
                tabButtons[i].setBackground(i == index ? rounded(COLOR_ACCENT, 10) : null);
                tabButtons[i].setTextColor(i == index ? Color.WHITE : COLOR_SUB);
            }
        }
        if (index == 1) reloadScripts();
        if (index == 2) {
            if (!hubLoadedOnce) {
                hubLoadedOnce = true;
                hubFetchPage();
            }
        }
        if (index == 3) refreshConsole();
        refreshStatus();
    }

    static void togglePanel() {
        panelVisible = !panelVisible;
        panel.setVisibility(panelVisible ? View.VISIBLE : View.GONE);
        fab.setVisibility(panelVisible || !showFab ? View.GONE : View.VISIBLE);
        if (panelVisible) {
            attachToWindow();
            refreshStatus();
        }
    }

    // --- status / console ---------------------------------------------------------

    static void refreshStatus() {
        boolean attached = UnitedOneBridge.nativeIsAttached() != 0;
        long place = attached ? UnitedOneBridge.nativePlaceId() : 0;
        boolean inGame = attached && place > 0;
        if (executorValue != null) {
            executorValue.setText(inGame ? "Attached" : (attached ? "Waiting for game" : "Not attached"));
            executorValue.setTextColor(inGame ? COLOR_GREEN : COLOR_AMBER);
        }
        if (statusDot != null) statusDot.setTextColor(inGame ? COLOR_GREEN : COLOR_AMBER);
        if (statusText != null) statusText.setText(inGame ? "attached" : "waiting");
        if (placeValue != null) placeValue.setText(inGame ? String.valueOf(place) : "—");
        if (identityValue != null) {
            int identity = attached ? UnitedOneBridge.nativeGetIdentity() : 0;
            identityValue.setText(identity > 0 ? String.valueOf(identity) : "—");
        }
        if (offsetsValue != null) {
            int count = UnitedOneBridge.nativeOffsetCount();
            offsetsValue.setText(count > 0 ? count + " entries" : "missing");
            offsetsValue.setTextColor(count > 0 ? COLOR_TEXT : 0xFFFF5C5C);
        }
    }

    static File dataDir() {
        File dir = new File(context.getFilesDir(), "UnitedOne");
        if (!dir.exists()) dir.mkdirs();
        return dir;
    }

    static void appendLocalLine(String line) {
        try {
            FileOutputStream out = new FileOutputStream(new File(dataDir(), "console.log"), true);
            out.write(("[ui] " + line + "\n").getBytes("UTF-8"));
            out.close();
        } catch (Throwable ignored) {
        }
        if (activeTab == 3) refreshConsole();
    }

    static void refreshConsole() {
        if (consoleView == null) return;
        try {
            File file = new File(dataDir(), "console.log");
            if (!file.exists()) {
                consoleView.setText("");
                return;
            }
            FileInputStream in = new FileInputStream(file);
            byte[] data = new byte[(int) Math.min(file.length(), 65536)];
            int read = in.read(data);
            in.close();
            if (read <= 0) {
                consoleView.setText("");
                return;
            }
            String text = new String(data, 0, read, "UTF-8");
            if (text.length() > 6000) text = text.substring(text.length() - 6000);
            consoleView.setText(text);
        } catch (Throwable ignored) {
        }
    }

    // --- scripts --------------------------------------------------------------------

    static void reloadScripts() {
        if (scriptList == null) return;
        scriptList.removeAllViews();
        String json = UnitedOneBridge.nativeListFiles("");
        List<String> names = new ArrayList<>();
        try {
            if (json != null && json.trim().startsWith("[")) {
                JSONArray array = new JSONArray(json);
                for (int i = 0; i < array.length(); ++i) names.add(array.getString(i));
            }
        } catch (Throwable ignored) {
        }
        Collections.sort(names, String.CASE_INSENSITIVE_ORDER);
        int shown = 0;
        for (final String name : names) {
            if (!name.toLowerCase().endsWith(".lua") && !name.toLowerCase().endsWith(".txt")) continue;
            LinearLayout row = new LinearLayout(context);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setBackground(roundedStroke(COLOR_CARD, 14, COLOR_STROKE));
            row.setPadding(dp(10), dp(6), dp(6), dp(6));
            TextView label = label(name, 13, COLOR_TEXT, true);
            label.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { editScript(name); }
            });
            row.addView(label, new LinearLayout.LayoutParams(0, dp(36), 1));
            Button run = button("Run", COLOR_ACCENT, Color.WHITE, 12.5f);
            run.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { runScriptFile(name); }
            });
            row.addView(run, new LinearLayout.LayoutParams(dp(56), dp(30)));
            LinearLayout.LayoutParams rowParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rowParams.topMargin = dp(6);
            scriptList.addView(row, rowParams);
            ++shown;
        }
        if (shown == 0) {
            TextView empty = label("No scripts yet — tap “+ New script”.", 13, COLOR_SUB, false);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(0, dp(20), 0, 0);
            scriptList.addView(empty);
        }
    }

    static void editScript(final String name) {
        executor.execute(new Runnable() {
            @Override public void run() {
                final String code = UnitedOneBridge.nativeReadFile(name);
                handler.post(new Runnable() {
                    @Override public void run() { openEditor(name, code == null ? "" : code, false); }
                });
            }
        });
    }

    static void runScriptFile(final String name) {
        executor.execute(new Runnable() {
            @Override public void run() {
                final String code = UnitedOneBridge.nativeReadFile(name);
                handler.post(new Runnable() {
                    @Override public void run() {
                        showTab(3);
                        runScript(name, code == null ? "" : code);
                    }
                });
            }
        });
    }

    // --- hub ---------------------------------------------------------------------------

    static void hubSearchTapped() {
        hubQuery = hubSearch != null ? hubSearch.getText().toString().trim() : "";
        hubPage = 1;
        hubItems.clear();
        renderHub();
        hubFetchPage();
    }

    static void hubFetchPage() {
        if (hubLoading) return;
        hubLoading = true;
        if (hubStatus != null) hubStatus.setText("Loading…");
        final String provider = hubProvider;
        final String query = hubQuery == null ? "" : hubQuery;
        final int page = hubPage;
        executor.execute(new Runnable() {
            @Override public void run() {
                String url;
                try {
                    String encoded = java.net.URLEncoder.encode(query, "UTF-8");
                    if ("RScripts".equals(provider)) {
                        url = "https://rscripts.net/api/v2/scripts?page=" + page
                                + "&orderBy=views&sort=desc" + (query.isEmpty() ? "" : "&search=" + encoded);
                    } else if (query.isEmpty()) {
                        url = "https://scriptblox.com/api/script/trending?page=" + page;
                    } else {
                        url = "https://scriptblox.com/api/script/search?q=" + encoded + "&page=" + page + "&max=20";
                    }
                    String[] response = UnitedOneBridge.httpRequest("GET", url,
                            "User-Agent: Mozilla/5.0 (Linux; Android 15) AppleWebKit/537.36\r\nAccept: application/json",
                            null, 20000);
                    final List<JSONObject> parsed = new ArrayList<>();
                    String error = null;
                    if (!"1".equals(response[0])) {
                        error = response[4];
                    } else {
                        String body = new String(android.util.Base64.decode(response[3], android.util.Base64.DEFAULT), "UTF-8");
                        parsed.addAll(parseHub(provider, body));
                    }
                    final String finalError = error;
                    handler.post(new Runnable() {
                        @Override public void run() {
                            hubLoading = false;
                            if (finalError != null) {
                                hubStatus.setText(provider + " error: " + finalError);
                                return;
                            }
                            if (page == 1) hubItems.clear();
                            hubItems.addAll(parsed);
                            hubStatus.setText(hubItems.isEmpty()
                                    ? "No results on " + provider
                                    : hubItems.size() + " scripts from " + provider + " (page " + page + ")");
                            renderHub();
                        }
                    });
                } catch (Throwable t) {
                    handler.post(new Runnable() {
                        @Override public void run() {
                            hubLoading = false;
                            hubStatus.setText("Hub error: " + t);
                        }
                    });
                }
            }
        });
    }

    static List<JSONObject> parseHub(String provider, String body) {
        List<JSONObject> items = new ArrayList<>();
        try {
            JSONObject root = new JSONObject(body);
            JSONArray scripts;
            if ("RScripts".equals(provider)) {
                scripts = root.optJSONArray("scripts");
            } else {
                JSONObject result = root.optJSONObject("result");
                scripts = result != null ? result.optJSONArray("scripts") : null;
            }
            if (scripts == null) return items;
            for (int i = 0; i < scripts.length(); ++i) {
                JSONObject script = scripts.optJSONObject(i);
                if (script == null) continue;
                JSONObject item = new JSONObject();
                item.put("provider", provider);
                item.put("title", script.optString("title", "Untitled"));
                String gameName = "";
                JSONObject game = script.optJSONObject("game");
                if (game != null) {
                    gameName = game.optString("name", "");
                    if (gameName.isEmpty()) {
                        String link = game.optString("gameLink", "");
                        int slash = link.lastIndexOf('/');
                        if (slash >= 0) gameName = link.substring(slash + 1).replace('-', ' ');
                    }
                }
                item.put("game", gameName);
                item.put("views", script.optLong("views", 0));
                item.put("key", script.optBoolean("key", script.optBoolean("keySystem", false)));
                item.put("patched", script.optBoolean("isPatched", false));
                item.put("verified", script.optBoolean("verified", false));
                String loader = "";
                if ("RScripts".equals(provider)) {
                    String raw = script.optString("rawScript", "");
                    if (!raw.isEmpty()) loader = "loadstring(game:HttpGet(\"" + raw + "\"))()";
                } else {
                    loader = script.optString("script", "");
                    if (loader.isEmpty()) {
                        String slug = script.optString("slug", "");
                        if (!slug.isEmpty()) loader = "loadstring(game:HttpGet(\"https://scriptblox.com/raw/" + slug + "\"))()";
                    }
                }
                if (loader.isEmpty()) continue;
                item.put("loader", loader);
                items.add(item);
            }
        } catch (Throwable ignored) {
        }
        return items;
    }

    static void renderHub() {
        if (hubResults == null) return;
        hubResults.removeAllViews();
        for (int i = 0; i < hubItems.size(); ++i) {
            final JSONObject item = hubItems.get(i);
            LinearLayout row = new LinearLayout(context);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setBackground(roundedStroke(COLOR_CARD, 14, COLOR_STROKE));
            row.setPadding(dp(10), dp(8), dp(8), dp(8));
            LinearLayout textBox = new LinearLayout(context);
            textBox.setOrientation(LinearLayout.VERTICAL);
            textBox.addView(label(item.optString("title"), 13, COLOR_TEXT, true));
            StringBuilder tags = new StringBuilder(item.optString("provider"));
            String game = item.optString("game");
            if (!game.isEmpty()) tags.append(" · ").append(game);
            long views = item.optLong("views", 0);
            if (views > 0) tags.append(" · ").append(views >= 1000 ? String.format("%.1fK", views / 1000.0) : String.valueOf(views)).append(" views");
            if (item.optBoolean("key")) tags.append(" · KEY");
            if (item.optBoolean("patched")) tags.append(" · PATCHED");
            if (item.optBoolean("verified")) tags.append(" · VERIFIED");
            textBox.addView(label(tags.toString(), 10.5f, COLOR_SUB, false));
            row.addView(textBox, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            LinearLayout buttons = new LinearLayout(context);
            buttons.setOrientation(LinearLayout.VERTICAL);
            Button run = button("Run", COLOR_ACCENT, Color.WHITE, 12.5f);
            run.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { hubRun(item); }
            });
            buttons.addView(run, new LinearLayout.LayoutParams(dp(56), dp(30)));
            Button save = button("Save", COLOR_CARD_ALT, COLOR_TEXT, 11.5f);
            save.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { hubSave(item); }
            });
            LinearLayout.LayoutParams saveParams = new LinearLayout.LayoutParams(dp(56), dp(26));
            saveParams.topMargin = dp(4);
            buttons.addView(save, saveParams);
            row.addView(buttons);
            LinearLayout.LayoutParams rowParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rowParams.topMargin = dp(6);
            hubResults.addView(row, rowParams);
        }
        if (!hubItems.isEmpty()) {
            Button more = button("Load more", COLOR_CARD, COLOR_TEXT, 13);
            more.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    if (hubLoading) return;
                    hubPage += 1;
                    hubFetchPage();
                }
            });
            LinearLayout.LayoutParams moreParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, dp(38));
            moreParams.topMargin = dp(8);
            hubResults.addView(more, moreParams);
        }
    }

    static void hubRun(JSONObject item) {
        final String title = item.optString("title");
        final String loader = item.optString("loader");
        showTab(3);
        appendLocalLine("hub: running " + title + " (" + item.optString("provider") + ")");
        executor.execute(new Runnable() {
            @Override public void run() {
                final String message = UnitedOneBridge.nativeExecute(loader, "=hub");
                handler.post(new Runnable() {
                    @Override public void run() {
                        appendLocalLine(message == null ? "hub: " + title + " finished"
                                : "hub: " + title + " finished: " + message);
                    }
                });
            }
        });
    }

    static void hubSave(JSONObject item) {
        String title = item.optString("title", "script");
        StringBuilder name = new StringBuilder();
        for (int i = 0; i < title.length() && name.length() < 40; ++i) {
            char c = title.charAt(i);
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) name.append(c);
            else if (name.length() > 0 && name.charAt(name.length() - 1) != '_') name.append('_');
        }
        if (name.length() == 0) name.append("hub_script");
        name.append(".lua");
        String error = UnitedOneBridge.nativeWriteFile(name.toString(), item.optString("loader"));
        appendLocalLine(error == null ? "hub: saved " + name : "hub: save failed: " + error);
    }

    // --- Drawing -------------------------------------------------------------------------

    public static void drawCreate(int id, String type) {
        if (drawView == null) return;
        drawView.create(id, type);
    }

    public static void drawUpdate(int id, String property, String value) {
        if (drawView == null) return;
        drawView.update(id, property, value);
    }

    public static void drawDestroy(int id) {
        if (drawView == null) return;
        drawView.destroy(id);
    }

    /** Renders Drawing.* objects (squares, circles, lines, triangles, quads, text). */
    static final class DrawView extends View {
        private final Map<Integer, Map<String, String>> objects = new HashMap<>();
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        DrawView(Context context) {
            super(context);
            setClickable(false);
            setFocusable(false);
        }

        void create(int id, String type) {
            Map<String, String> props = new HashMap<>();
            props.put("Type", type);
            props.put("Visible", "true");
            objects.put(id, props);
            postInvalidate();
        }

        void update(int id, String property, String value) {
            Map<String, String> props = objects.get(id);
            if (props == null) return;
            props.put(property, value);
            postInvalidate();
        }

        void destroy(int id) {
            objects.remove(id);
            postInvalidate();
        }

        private float num(Map<String, String> props, String key, float fallback) {
            String value = props.get(key);
            if (value == null) return fallback;
            try {
                return Float.parseFloat(value.trim());
            } catch (Throwable t) {
                return fallback;
            }
        }

        private int color(Map<String, String> props, String key, int fallback) {
            String value = props.get(key);
            if (value == null) return fallback;
            try {
                return Color.parseColor(value.trim());
            } catch (Throwable t) {
                return fallback;
            }
        }

        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            for (Map<String, String> props : objects.values()) {
                if (!"true".equalsIgnoreCase(props.get("Visible"))) continue;
                String type = props.get("Type");
                if (type == null) continue;
                int fill = color(props, "Color", Color.WHITE);
                float transparency = num(props, "Transparency", 0f);
                int alpha = (int) (255 * Math.max(0f, Math.min(1f, 1f - transparency)));
                paint.setColor((fill & 0x00FFFFFF) | (alpha << 24));
                paint.setStyle(Paint.Style.FILL);
                float x = num(props, "X", 0), y = num(props, "Y", 0);
                float w = num(props, "SizeX", num(props, "Size", 0)), h = num(props, "SizeY", num(props, "Size", 0));
                float x2 = num(props, "X2", x + w), y2 = num(props, "Y2", y + h);
                float thickness = num(props, "Thickness", 1);
                switch (type) {
                    case "Square":
                        canvas.drawRect(x, y, x + w, y + h, paint);
                        break;
                    case "Circle":
                        canvas.drawCircle(x, y, num(props, "Radius", w / 2f), paint);
                        break;
                    case "Line":
                        paint.setStrokeWidth(thickness);
                        paint.setStyle(Paint.Style.STROKE);
                        canvas.drawLine(x, y, x2, y2, paint);
                        break;
                    case "Triangle": {
                        Path path = new Path();
                        path.moveTo(num(props, "X1", x), num(props, "Y1", y));
                        path.lineTo(num(props, "X2", x2), num(props, "Y2", y2));
                        path.lineTo(num(props, "X3", x), num(props, "Y3", y2));
                        path.close();
                        canvas.drawPath(path, paint);
                        break;
                    }
                    case "Quad": {
                        Path path = new Path();
                        path.moveTo(num(props, "X1", x), num(props, "Y1", y));
                        path.lineTo(num(props, "X2", x2), num(props, "Y2", y));
                        path.lineTo(num(props, "X3", x2), num(props, "Y3", y2));
                        path.lineTo(num(props, "X4", x), num(props, "Y4", y2));
                        path.close();
                        canvas.drawPath(path, paint);
                        break;
                    }
                    case "Text": {
                        String text = props.get("Text");
                        if (text == null) text = "";
                        paint.setTextSize(num(props, "Size", 14));
                        float center = paint.measureText(text) / 2f;
                        canvas.drawText(text, x - center, y, paint);
                        break;
                    }
                    default:
                        break;
                }
            }
        }
    }
}
