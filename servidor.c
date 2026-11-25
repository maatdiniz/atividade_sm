#include <gtk/gtk.h>
#include <gst/gst.h>
#include <string.h>

typedef struct {
    GtkWidget  *janela;
    GtkWidget  *entry_ip;
    GtkWidget  *spin_porta;
    GtkWidget  *combo_res;
    GtkWidget  *combo_fps;
    GtkWidget  *combo_preset;
    GtkWidget  *spin_bitrate;
    GtkWidget  *btn_iniciar;
    GtkWidget  *btn_parar;
    GtkWidget  *lbl_estado;

    GstElement *pipeline;
    guint       bus_watch_id;
} ServidorApp;

static void atualizar_estado_ui(ServidorApp *app, const gchar *texto, gboolean ativo)
{
    gtk_label_set_text(GTK_LABEL(app->lbl_estado), texto);
    gtk_widget_set_sensitive(app->btn_iniciar, !ativo);
    gtk_widget_set_sensitive(app->btn_parar, ativo);
    gtk_widget_set_sensitive(app->entry_ip, !ativo);
    gtk_widget_set_sensitive(app->spin_porta, !ativo);
    gtk_widget_set_sensitive(app->combo_res, !ativo);
    gtk_widget_set_sensitive(app->combo_fps, !ativo);
    gtk_widget_set_sensitive(app->combo_preset, !ativo);
    gtk_widget_set_sensitive(app->spin_bitrate, !ativo);
}

static void parar_pipeline(ServidorApp *app)
{
    if (app->bus_watch_id != 0) {
        g_source_remove(app->bus_watch_id);
        app->bus_watch_id = 0;
    }
    if (app->pipeline != NULL) {
        gst_element_set_state(app->pipeline, GST_STATE_NULL);
        gst_object_unref(app->pipeline);
        app->pipeline = NULL;
    }
}

static gboolean ao_receber_mensagem_bus(GstBus *bus, GstMessage *msg, gpointer dados)
{
    ServidorApp *app = dados;
    (void)bus;

    switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR: {
        GError *erro = NULL;
        gchar *detalhes = NULL;
        gst_message_parse_error(msg, &erro, &detalhes);
        gchar *texto = g_strdup_printf("Erro (%s): %s",
                                       GST_OBJECT_NAME(msg->src), erro->message);
        atualizar_estado_ui(app, texto, FALSE);
        g_free(texto);
        g_error_free(erro);
        g_free(detalhes);
        parar_pipeline(app);
        return FALSE;
    }
    case GST_MESSAGE_EOS:
        atualizar_estado_ui(app, "Transmissao finalizada (EOS).", FALSE);
        parar_pipeline(app);
        return FALSE;
    case GST_MESSAGE_STATE_CHANGED:
        if (GST_MESSAGE_SRC(msg) == GST_OBJECT(app->pipeline)) {
            GstState novo;
            gst_message_parse_state_changed(msg, NULL, &novo, NULL);
            if (novo == GST_STATE_PLAYING) {
                const gchar *ip = gtk_entry_get_text(GTK_ENTRY(app->entry_ip));
                gint porta = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->spin_porta));
                gchar *texto = g_strdup_printf("Transmitindo MPEG-TS/UDP para %s:%d", ip, porta);
                atualizar_estado_ui(app, texto, TRUE);
                g_free(texto);
            }
        }
        break;
    default:
        break;
    }
    return TRUE;
}

static gboolean obter_resolucao(const gchar *texto, gint *largura, gint *altura)
{
    if (g_strcmp0(texto, "320x240") == 0) {
        *largura = 320;
        *altura = 240;
        return TRUE;
    }
    if (g_strcmp0(texto, "640x360") == 0) {
        *largura = 640;
        *altura = 360;
        return TRUE;
    }
    if (g_strcmp0(texto, "1280x720") == 0) {
        *largura = 1280;
        *altura = 720;
        return TRUE;
    }
    return FALSE;
}

static void ao_clicar_iniciar(GtkButton *botao, gpointer dados)
{
    ServidorApp *app = dados;
    (void)botao;

    if (app->pipeline != NULL)
        return;

    const gchar *ip_raw = gtk_entry_get_text(GTK_ENTRY(app->entry_ip));
    gchar *ip = g_strstrip(g_strdup(ip_raw ? ip_raw : ""));
    gint porta = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->spin_porta));
    gint bitrate = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->spin_bitrate));

    gchar *res_str = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(app->combo_res));
    gchar *fps_str = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(app->combo_fps));
    gchar *preset = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(app->combo_preset));

    gint largura = 640, altura = 360;
    gint fps = fps_str ? (gint)g_ascii_strtoll(fps_str, NULL, 10) : 25;

    if (ip[0] == '\0' || porta < 1 || porta > 65535 || bitrate < 50 ||
        !obter_resolucao(res_str, &largura, &altura) || fps <= 0 || preset == NULL) {
        atualizar_estado_ui(app, "Erro: verifique IP, porta e parametros de qualidade.", FALSE);
        g_free(ip);
        g_free(res_str);
        g_free(fps_str);
        g_free(preset);
        return;
    }

    GstElement *pipeline = gst_pipeline_new("servidor-video");
    GstElement *src      = gst_element_factory_make("videotestsrc", "fonte");
    GstElement *capsf    = gst_element_factory_make("capsfilter", "formato");
    GstElement *conv     = gst_element_factory_make("videoconvert", "conversor");
    GstElement *enc      = gst_element_factory_make("x264enc", "codificador");
    GstElement *parse    = gst_element_factory_make("h264parse", "parser");
    GstElement *mux      = gst_element_factory_make("mpegtsmux", "muxer");
    GstElement *udp      = gst_element_factory_make("udpsink", "udp");

    if (!pipeline || !src || !capsf || !conv || !enc || !parse || !mux || !udp) {
        atualizar_estado_ui(app, "Erro: plugin GStreamer ausente (x264enc/mpegtsmux/udpsink).", FALSE);
        if (pipeline) gst_object_unref(pipeline);
        if (src) gst_object_unref(src);
        if (capsf) gst_object_unref(capsf);
        if (conv) gst_object_unref(conv);
        if (enc) gst_object_unref(enc);
        if (parse) gst_object_unref(parse);
        if (mux) gst_object_unref(mux);
        if (udp) gst_object_unref(udp);
        g_free(ip);
        g_free(res_str);
        g_free(fps_str);
        g_free(preset);
        return;
    }

    g_object_set(src, "is-live", TRUE, "pattern", 18 /* ball */, NULL);

    gchar *caps_str = g_strdup_printf(
        "video/x-raw, width=%d, height=%d, framerate=%d/1",
        largura, altura, fps);
    GstCaps *caps = gst_caps_from_string(caps_str);
    g_object_set(capsf, "caps", caps, NULL);
    gst_caps_unref(caps);
    g_free(caps_str);

    g_object_set(enc,
                 "bitrate", (guint)bitrate,
                 "key-int-max", (guint)fps,
                 NULL);
    gst_util_set_object_arg(G_OBJECT(enc), "tune", "zerolatency");
    gst_util_set_object_arg(G_OBJECT(enc), "speed-preset", preset);
    g_object_set(parse, "config-interval", -1, NULL);
    g_object_set(mux, "alignment", 7, NULL);
    g_object_set(udp, "host", ip, "port", porta, "sync", FALSE, NULL);

    gst_bin_add_many(GST_BIN(pipeline), src, capsf, conv, enc, parse, mux, udp, NULL);
    if (!gst_element_link_many(src, capsf, conv, enc, parse, mux, udp, NULL)) {
        atualizar_estado_ui(app, "Erro: falha ao conectar elementos da pipeline.", FALSE);
        gst_object_unref(pipeline);
        g_free(ip);
        g_free(res_str);
        g_free(fps_str);
        g_free(preset);
        return;
    }

    app->pipeline = pipeline;
    GstBus *bus = gst_element_get_bus(pipeline);
    app->bus_watch_id = gst_bus_add_watch(bus, ao_receber_mensagem_bus, app);
    gst_object_unref(bus);

    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        atualizar_estado_ui(app, "Erro: nao foi possivel iniciar a pipeline.", FALSE);
        parar_pipeline(app);
    } else {
        atualizar_estado_ui(app, "Iniciando transmissao...", TRUE);
    }

    g_free(ip);
    g_free(res_str);
    g_free(fps_str);
    g_free(preset);
}

static void ao_clicar_parar(GtkButton *botao, gpointer dados)
{
    ServidorApp *app = dados;
    (void)botao;

    parar_pipeline(app);
    atualizar_estado_ui(app, "Parado", FALSE);
}

static void ao_fechar_janela(GtkWidget *widget, gpointer dados)
{
    ServidorApp *app = dados;
    (void)widget;

    parar_pipeline(app);
    gtk_main_quit();
}

int main(int argc, char *argv[])
{
    gst_init(&argc, &argv);
    gtk_init(&argc, &argv);

    ServidorApp app = { 0 };

    app.janela = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app.janela), "Servidor Multimidia (Transmissor MPEG-TS/UDP)");
    gtk_window_set_default_size(GTK_WINDOW(app.janela), 460, 320);
    gtk_container_set_border_width(GTK_CONTAINER(app.janela), 14);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_add(GTK_CONTAINER(app.janela), vbox);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_box_pack_start(GTK_BOX(vbox), grid, FALSE, FALSE, 0);

    app.entry_ip = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(app.entry_ip), "127.0.0.1");
    gtk_entry_set_placeholder_text(GTK_ENTRY(app.entry_ip), "Ex.: 192.168.10.2");
    gtk_widget_set_hexpand(app.entry_ip, TRUE);

    app.spin_porta = gtk_spin_button_new_with_range(1, 65535, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(app.spin_porta), 5000);

    app.combo_res = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_res), "320x240");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_res), "640x360");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_res), "1280x720");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.combo_res), 1);

    app.combo_fps = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_fps), "15");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_fps), "25");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_fps), "30");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.combo_fps), 1);

    app.combo_preset = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_preset), "ultrafast");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_preset), "fast");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.combo_preset), "medium");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.combo_preset), 0);

    app.spin_bitrate = gtk_spin_button_new_with_range(100, 5000, 100);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(app.spin_bitrate), 500);

    const char *rotulos[] = {
        "IP de destino:", "Porta UDP:", "Resolucao:",
        "Framerate (FPS):", "Preset x264:", "Bitrate (kbps):"
    };
    GtkWidget *campos[] = {
        app.entry_ip, app.spin_porta, app.combo_res,
        app.combo_fps, app.combo_preset, app.spin_bitrate
    };
    for (int i = 0; i < 6; i++) {
        GtkWidget *lbl = gtk_label_new(rotulos[i]);
        gtk_widget_set_halign(lbl, GTK_ALIGN_END);
        gtk_grid_attach(GTK_GRID(grid), lbl, 0, i, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), campos[i], 1, i, 1, 1);
    }

    GtkWidget *hbox_botoes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    app.btn_iniciar = gtk_button_new_with_label("Iniciar");
    app.btn_parar = gtk_button_new_with_label("Interromper");
    gtk_widget_set_sensitive(app.btn_parar, FALSE);
    gtk_box_pack_start(GTK_BOX(hbox_botoes), app.btn_iniciar, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hbox_botoes), app.btn_parar, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), hbox_botoes, FALSE, FALSE, 4);

    app.lbl_estado = gtk_label_new("Parado");
    gtk_widget_set_halign(app.lbl_estado, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(app.lbl_estado), TRUE);
    gtk_box_pack_start(GTK_BOX(vbox), app.lbl_estado, FALSE, FALSE, 4);

    g_signal_connect(app.btn_iniciar, "clicked", G_CALLBACK(ao_clicar_iniciar), &app);
    g_signal_connect(app.btn_parar, "clicked", G_CALLBACK(ao_clicar_parar), &app);
    g_signal_connect(app.janela, "destroy", G_CALLBACK(ao_fechar_janela), &app);

    gtk_widget_show_all(app.janela);
    gtk_main();
    return 0;
}
