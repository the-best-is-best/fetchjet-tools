#include "session.h"
#include <webkit2/webkit2.h>

namespace {
browser::Session session;
GtkNotebook *tabs;
GtkWidget *review;
WebKitWebContext *context;
int result = 1;

WebKitWebView *current() {
    return WEBKIT_WEB_VIEW(gtk_notebook_get_nth_page(tabs, gtk_notebook_get_current_page(tabs)));
}

void offer(GtkButton *, gpointer) {
    auto url = static_cast<const char *>(g_object_get_data(G_OBJECT(current()), "offer"));
    if (url) result = session.offer(url);
    gtk_main_quit();
}

void update(WebKitWebView *view, const char *url) {
    g_object_set_data_full(G_OBJECT(view), "offer", g_strdup(url), g_free);
    if (view == current()) {
        gtk_button_set_label(GTK_BUTTON(review), url ? url : "—");
        gtk_widget_set_sensitive(review, url != nullptr);
    }
}

gboolean decide(WebKitWebView *view, WebKitPolicyDecision *decision, WebKitPolicyDecisionType type, gpointer) {
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
        auto action = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(decision));
        auto request = webkit_navigation_action_get_request(action);
        auto uri = webkit_uri_request_get_uri(request);
        update(view, nullptr);
        if (uri && session.allows(uri) && !g_strcmp0(webkit_uri_request_get_http_method(request), "GET"))
            return FALSE;
    } else if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
        auto response = WEBKIT_RESPONSE_POLICY_DECISION(decision);
        auto resource = webkit_response_policy_decision_get_response(response);
        auto uri = webkit_uri_response_get_uri(resource);
        if (uri && session.allows(uri)) {
            auto headers = webkit_uri_response_get_http_headers(resource);
            auto disposition = headers ? soup_message_headers_get_one(headers, "Content-Disposition") : nullptr;
            if (webkit_response_policy_decision_is_mime_type_supported(response) && !disposition) return FALSE;
            if (webkit_response_policy_decision_is_main_frame_main_resource(response) &&
                webkit_uri_response_get_status_code(resource) == 200 && session.selectable(uri)) {
                webkit_policy_decision_ignore(decision);
                update(view, uri);
#ifdef FJ_LOCAL_TEST
                if (view == current()) gtk_button_clicked(GTK_BUTTON(review));
#endif
                return TRUE;
            }
        }
    }
    webkit_policy_decision_ignore(decision);
    return TRUE;
}

void add(GtkButton *, gpointer) {
    if (gtk_notebook_get_n_pages(tabs) >= 8) return;
    auto widget = webkit_web_view_new_with_context(context);
    auto view = WEBKIT_WEB_VIEW(widget);
    auto settings = webkit_web_view_get_settings(view);
    webkit_settings_set_enable_javascript(settings, FALSE);
    webkit_settings_set_enable_html5_local_storage(settings, FALSE);
    g_signal_connect(view, "decide-policy", G_CALLBACK(decide), nullptr);
    g_signal_connect(view, "authenticate", G_CALLBACK(+[](WebKitWebView *, WebKitAuthenticationRequest *r, gpointer) -> gboolean {
        webkit_authentication_request_cancel(r);
        return TRUE;
    }), nullptr);
    g_signal_connect(view, "permission-request", G_CALLBACK(+[](WebKitWebView *, WebKitPermissionRequest *r, gpointer) -> gboolean {
        webkit_permission_request_deny(r);
        return TRUE;
    }), nullptr);
    g_signal_connect(view, "context-menu", G_CALLBACK(+[](WebKitWebView *, WebKitContextMenu *, GdkEvent *, WebKitHitTestResult *, gpointer) -> gboolean {
        return TRUE;
    }), nullptr);
    auto label = gtk_label_new("…");
    gtk_label_set_max_width_chars(GTK_LABEL(label), 24);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    g_signal_connect_object(view, "notify::uri", G_CALLBACK(+[](WebKitWebView *v, GParamSpec *, gpointer data) {
        gtk_label_set_text(GTK_LABEL(data), webkit_web_view_get_uri(v));
    }), label, G_CONNECT_DEFAULT);
    int index = gtk_notebook_append_page(tabs, widget, label);
    gtk_widget_show_all(GTK_WIDGET(tabs));
    gtk_notebook_set_current_page(tabs, index);
    webkit_web_view_load_uri(view, session.initial.c_str());
}
}

int main() {
    if (!session.begin() || !gtk_init_check(nullptr, nullptr)) return 1;
    context = webkit_web_context_new_ephemeral();
    g_signal_connect(context, "download-started", G_CALLBACK(+[](WebKitWebContext *, WebKitDownload *d, gpointer) {
        webkit_download_cancel(d);
    }), nullptr);
    auto window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(window), 960, 640);
    gtk_window_set_title(GTK_WINDOW(window), "FetchJet Browser");
    auto box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    auto bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_container_add(GTK_CONTAINER(window), box);
    gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 4);
    tabs = GTK_NOTEBOOK(gtk_notebook_new());
    gtk_box_pack_start(GTK_BOX(box), GTK_WIDGET(tabs), TRUE, TRUE, 0);
    auto button = [bar](const char *text, void (*fn)(GtkButton *, gpointer)) {
        auto b = gtk_button_new_with_label(text);
        gtk_container_add(GTK_CONTAINER(bar), b);
        g_signal_connect(b, "clicked", G_CALLBACK(fn), nullptr);
        return b;
    };
    button("←", [](GtkButton *, gpointer){ webkit_web_view_go_back(current()); });
    button("→", [](GtkButton *, gpointer){ webkit_web_view_go_forward(current()); });
    button("↻", [](GtkButton *, gpointer){ webkit_web_view_reload(current()); });
    [[maybe_unused]] auto plus = button("+", add);
    [[maybe_unused]] auto minus = button("×", [](GtkButton *, gpointer){
        if (gtk_notebook_get_n_pages(tabs) == 1) gtk_main_quit();
        else gtk_notebook_remove_page(tabs, gtk_notebook_get_current_page(tabs));
    });
    review = button("—", offer);
    auto label = GTK_LABEL(gtk_bin_get_child(GTK_BIN(review)));
    gtk_label_set_ellipsize(label, PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(label, 70);
    g_signal_connect(tabs, "switch-page", G_CALLBACK(+[](GtkNotebook *, GtkWidget *page, guint, gpointer) {
        auto url = static_cast<const char *>(g_object_get_data(G_OBJECT(page), "offer"));
        gtk_button_set_label(GTK_BUTTON(review), url ? url : "—");
        gtk_widget_set_sensitive(review, url != nullptr);
    }), nullptr);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
    g_timeout_add(200, [](gpointer) -> gboolean {
        if (session.alive()) return G_SOURCE_CONTINUE;
        gtk_main_quit();
        return G_SOURCE_REMOVE;
    }, nullptr);
    if (!session.ready()) return 1;
    add(nullptr, nullptr);
    gtk_widget_show_all(window);
#ifdef FJ_LOCAL_TEST
    auto first = current();
    gtk_button_clicked(GTK_BUTTON(plus));
    if (current() == first || gtk_notebook_get_n_pages(tabs) != 2) return 4;
    setExpanded(true);
    if (!gtk_widget_get_visible(control(first, "close"))) return 7;
    gtk_button_clicked(GTK_BUTTON(control(first, "choose")));
    if (current() != first) return 5;
    auto second = WEBKIT_WEB_VIEW(gtk_notebook_get_nth_page(tabs, 1));
    gtk_button_clicked(GTK_BUTTON(control(second, "close")));
    setExpanded(false);
    if (gtk_widget_get_visible(control(first, "close"))) return 8;
    if (current() != first || gtk_notebook_get_n_pages(tabs) != 1) return 6;
#endif
    gtk_main();
    return result;
}
