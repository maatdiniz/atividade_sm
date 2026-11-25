#include <gtk/gtk.h>
#include <gst/gst.h>

typedef struct {
    GtkWidget  *janela;
    GtkWidget  *spin_porta;
    GtkWidget  *btn_iniciar;
    GtkWidget  *btn_parar;
    GtkWidget  *lbl_estado;

    GstElement *pipeline;
    GstElement *parse;
    guint       bus_watch_id;
    gboolean    video_recebido;
    gint        porta_ativa;
} ClienteApp;

static void atualizar_estado_ui(ClienteApp *app, const gchar *texto, gboolean ativo)
{
    gtk_label_set_text(GTK_LABEL(app->lbl_estado), texto);
    gtk_widget_set_sensitive(app->btn_iniciar, !ativo);
    gtk_widget_set_sensitive(app->btn_parar, ativo);
    gtk_widget_set_sensitive(app->spin_porta, !ativo);
}

static gboolean notificar_video_recebido_ui(gpointer dados)
{
    ClienteApp *app = dados;
    if (app->pipeline != NULL && app->video_recebido) {
        gchar *texto = g_strdup_printf("Recebendo video na porta UDP %d", app->porta_ativa);
        gtk_label_set_text(GTK_LABEL(app->lbl_estado), texto);
        g_free(texto);
    }
    return G_SOURCE_REMOVE;
}

static GstPadProbeReturn sonda_frame_recebido(GstPad *pad, GstPadProbeInfo *info, gpointer dados)
{
    ClienteApp *app = dados;
    (void)pad;
    (void)info;

    if (!app->video_recebido) {
        app->video_recebido = TRUE;
        g_idle_add(notificar_video_recebido_ui, app);
    }
    return GST_PAD_PROBE_OK;
}

static void ao_adicionar_pad_tsdemux(GstElement *demux, GstPad *novo_pad, gpointer dados)
{
    ClienteApp *app = dados;
    (void)demux;

    GstCaps *caps = gst_pad_get_current_caps(novo_pad);
    if (caps == NULL)
        caps = gst_pad_query_caps(novo_pad, NULL);

    if (caps != NULL && gst_caps_get_size(caps) > 0) {
        const GstStructure *st = gst_caps_get_structure(caps, 0);
        const gchar *nome = gst_structure_get_name(st);
        if (g_str_has_prefix(nome, "video/")) {
            GstPad *sink_pad = gst_element_get_static_pad(app->parse, "sink");
            if (sink_pad != NULL) {
                if (!gst_pad_is_linked(sink_pad))
                    gst_pad_link(novo_pad, sink_pad);
                gst_object_unref(sink_pad);
            }
        }
    }
    if (caps != NULL)
        gst_caps_unref(caps);
}

static void parar_pipeline(ClienteApp *app)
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
    app->parse = NULL;
    app->video_recebido = FALSE;
}

static gboolean ao_receber_mensagem_bus(GstBus *bus, GstMessage *msg, gpointer dados)
{
    ClienteApp *app = dados;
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
    case GST_MESSAGE_ELEMENT:
        if (gst_message_has_name(msg, "GstUDPSrcTimeout")) {
            app->video_recebido = FALSE;
            gchar *texto = g_strdup_printf(
                "Aguardando pacotes na porta UDP %d (nenhum dado recebido ainda)",
                app->porta_ativa);
            gtk_label_set_text(GTK_LABEL(app->lbl_estado), texto);
            g_free(texto);
        }
        break;
    case GST_MESSAGE_EOS:
        atualizar_estado_ui(app, "Fluxo encerrado (EOS).", FALSE);
        parar_pipeline(app);
        return FALSE;
    case GST_MESSAGE_STATE_CHANGED:
        if (GST_MESSAGE_SRC(msg) == GST_OBJECT(app->pipeline)) {
            GstState novo;
            gst_message_parse_state_changed(msg, NULL, &novo, NULL);
            if (novo == GST_STATE_PLAYING && !app->video_recebido) {
                gchar *texto = g_strdup_printf(
                    "Escutando na porta UDP %d (aguardando primeiro quadro de video...)",
                    app->porta_ativa);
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

static void ao_clicar_iniciar(GtkButton *botao, gpointer dados)
{
    ClienteApp *app = dados;
    (void)botao;

    if (app->pipeline != NULL)
        return;

    gint porta = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->spin_porta));
    if (porta < 1 || porta > 65535) {
        atualizar_estado_ui(app, "Erro: porta UDP invalida (use 1-65535).", FALSE);
        return;
    }

    GstElement *pipeline = gst_pipeline_new("cliente-video");
    GstElement *udp      = gst_element_factory_make("udpsrc", "udp");
    GstElement *demux    = gst_element_factory_make("tsdemux", "demuxer");
    GstElement *parse    = gst_element_factory_make("h264parse", "parser");
    GstElement *dec      = gst_element_factory_make("avdec_h264", "decodificador");
    GstElement *conv     = gst_element_factory_make("videoconvert", "conversor");
    GstElement *sink     = gst_element_factory_make("autovideosink", "saida");

    if (!pipeline || !udp || !demux || !parse || !dec || !conv || !sink) {
        atualizar_estado_ui(app, "Erro: plugin GStreamer ausente (tsdemux/avdec_h264/autovideosink).", FALSE);
        if (pipeline) gst_object_unref(pipeline);
        if (udp) gst_object_unref(udp);
        if (demux) gst_object_unref(demux);
        if (parse) gst_object_unref(parse);
        if (dec) gst_object_unref(dec);
        if (conv) gst_object_unref(conv);
        if (sink) gst_object_unref(sink);
        return;
    }

    g_object_set(udp,
                 "address", "0.0.0.0",
                 "port", porta,
                 "reuse", FALSE,
                 "timeout", (guint64)(3 * GST_SECOND),
                 NULL);

    gst_bin_add_many(GST_BIN(pipeline), udp, demux, parse, dec, conv, sink, NULL);
    if (!gst_element_link(udp, demux) ||
        !gst_element_link_many(parse, dec, conv, sink, NULL)) {
        atualizar_estado_ui(app, "Erro: falha ao conectar elementos da pipeline.", FALSE);
        gst_object_unref(pipeline);
        return;
    }

    app->pipeline = pipeline;
    app->parse = parse;
    app->video_recebido = FALSE;
    app->porta_ativa = porta;

    g_signal_connect(demux, "pad-added", G_CALLBACK(ao_adicionar_pad_tsdemux), app);

    GstPad *dec_src = gst_element_get_static_pad(dec, "src");
    if (dec_src != NULL) {
        gst_pad_add_probe(dec_src, GST_PAD_PROBE_TYPE_BUFFER, sonda_frame_recebido, app, NULL);
        gst_object_unref(dec_src);
    }

    GstBus *bus = gst_element_get_bus(pipeline);
    app->bus_watch_id = gst_bus_add_watch(bus, ao_receber_mensagem_bus, app);
    gst_object_unref(bus);

    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        atualizar_estado_ui(app, "Erro: nao foi possivel abrir a porta UDP.", FALSE);
        parar_pipeline(app);
    } else {
        gchar *texto = g_strdup_printf("Iniciando escuta na porta UDP %d...", porta);
        atualizar_estado_ui(app, texto, TRUE);
        g_free(texto);
    }
}

static void ao_clicar_parar(GtkButton *botao, gpointer dados)
{
    ClienteApp *app = dados;
    (void)botao;

    parar_pipeline(app);
    atualizar_estado_ui(app, "Parado", FALSE);
}

static void ao_fechar_janela(GtkWidget *widget, gpointer dados)
{
    ClienteApp *app = dados;
    (void)widget;

    parar_pipeline(app);
    gtk_main_quit();
}

int main(int argc, char *argv[])
{
    gst_init(&argc, &argv);
    gtk_init(&argc, &argv);

    ClienteApp app = { 0 };

    app.janela = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app.janela), "Cliente Multimidia (Receptor MPEG-TS/UDP)");
    gtk_window_set_default_size(GTK_WINDOW(app.janela), 420, 180);
    gtk_container_set_border_width(GTK_CONTAINER(app.janela), 14);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_add(GTK_CONTAINER(app.janela), vbox);

    GtkWidget *hbox_porta = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *lbl_porta = gtk_label_new("Porta UDP de recepcao:");
    app.spin_porta = gtk_spin_button_new_with_range(1, 65535, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(app.spin_porta), 5000);
    gtk_box_pack_start(GTK_BOX(hbox_porta), lbl_porta, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox_porta), app.spin_porta, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), hbox_porta, FALSE, FALSE, 0);

    GtkWidget *hbox_botoes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    app.btn_iniciar = gtk_button_new_with_label("Iniciar");
    app.btn_parar = gtk_button_new_with_label("Interromper");
    gtk_widget_set_sensitive(app.btn_parar, FALSE);
    gtk_box_pack_start(GTK_BOX(hbox_botoes), app.btn_iniciar, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hbox_botoes), app.btn_parar, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), hbox_botoes, FALSE, FALSE, 4);

    app.lbl_estado = gtk_label_new("Parado (video abre em janela separada via autovideosink)");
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
