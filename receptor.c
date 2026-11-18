#include <errno.h>
#include <gst/gst.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    GMainLoop  *loop;
    GstElement *jitterbuffer;
    gchar      *endereco;
    gint        porta;
    gint        latencia;
} App;

static volatile sig_atomic_t encerrar_solicitado = 0;

static void ao_receber_sinal(int sig)
{
    (void)sig;
    encerrar_solicitado = 1;
}

static gboolean verificar_encerramento(gpointer dados)
{
    GMainLoop *loop = dados;
    if (encerrar_solicitado) {
        g_print("\nEncerrando receptor...\n");
        fflush(stdout);
        g_main_loop_quit(loop);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean encerrar_por_tempo(gpointer dados)
{
    GMainLoop *loop = dados;
    g_print("\nDuracao maxima atingida. Encerrando receptor...\n");
    fflush(stdout);
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static gboolean parse_inteiro(const char *texto, gint *saida)
{
    char *endptr = NULL;
    long val;

    if (texto == NULL || *texto == '\0')
        return FALSE;

    errno = 0;
    val = strtol(texto, &endptr, 10);
    if (errno == ERANGE || endptr == texto || *endptr != '\0' ||
        val < G_MININT || val > G_MAXINT)
        return FALSE;

    *saida = (gint)val;
    return TRUE;
}

static gboolean carregar_string_ini(GKeyFile *kf, const char *grupo,
                                    const char *chave, gchar **destino)
{
    GError *err = NULL;
    gchar *val;

    if (*destino != NULL || !g_key_file_has_group(kf, grupo) ||
        !g_key_file_has_key(kf, grupo, chave, NULL))
        return TRUE;

    val = g_key_file_get_string(kf, grupo, chave, &err);
    if (err != NULL) {
        g_printerr("ERRO no arquivo de configuracao [%s] %s: %s\n",
                   grupo, chave, err->message);
        g_error_free(err);
        return FALSE;
    }
    *destino = g_strstrip(val);
    return TRUE;
}

static gboolean carregar_int_ini(GKeyFile *kf, const char *grupo,
                                 const char *chave, gint *destino)
{
    GError *err = NULL;
    gint val;

    if (*destino != G_MININT || !g_key_file_has_group(kf, grupo) ||
        !g_key_file_has_key(kf, grupo, chave, NULL))
        return TRUE;

    val = g_key_file_get_integer(kf, grupo, chave, &err);
    if (err != NULL) {
        g_printerr("ERRO no arquivo de configuracao [%s] %s: %s\n",
                   grupo, chave, err->message);
        g_error_free(err);
        return FALSE;
    }
    *destino = val;
    return TRUE;
}

static GstElement *criar(const char *fabrica, const char *nome)
{
    GstElement *e = gst_element_factory_make(fabrica, nome);
    if (e == NULL)
        g_printerr("ERRO: elemento '%s' nao encontrado. Confira a instalacao "
                   "dos plugins do GStreamer.\n", fabrica);
    return e;
}

static GstPadProbeReturn sonda_perdas(GstPad *pad, GstPadProbeInfo *info, gpointer dados)
{
    GstEvent *ev = GST_PAD_PROBE_INFO_EVENT(info);
    (void)pad;
    (void)dados;

    if (GST_EVENT_TYPE(ev) == GST_EVENT_CUSTOM_DOWNSTREAM &&
        gst_event_has_name(ev, "GstRTPPacketLost")) {
        const GstStructure *s = gst_event_get_structure(ev);
        guint seq = 0;
        guint64 duracao = 0;
        gst_structure_get_uint(s, "seqnum", &seq);
        gst_structure_get_uint64(s, "duration", &duracao);
        g_print("PERDA: pacote %u nao chegou a tempo (%.1f ms de audio)\n",
                seq, duracao / 1e6);
        fflush(stdout);
    }
    return GST_PAD_PROBE_OK;
}

static void imprimir_estatisticas(App *app, gboolean resumo_final)
{
    GstStructure *st = NULL;
    guint64 entregues = 0, perdidos = 0, atrasados = 0, jitter = 0;

    g_object_get(app->jitterbuffer, "stats", &st, NULL);
    if (st != NULL) {
        gst_structure_get_uint64(st, "num-pushed", &entregues);
        gst_structure_get_uint64(st, "num-lost", &perdidos);
        gst_structure_get_uint64(st, "num-late", &atrasados);
        gst_structure_get_uint64(st, "avg-jitter", &jitter);
        gst_structure_free(st);
    }

    guint64 total = entregues + perdidos;
    if (resumo_final) {
        g_print("\n=== Resumo final ===\n");
        g_print("Escuta: %s:%d | Latencia do rtpjitterbuffer: %d ms\n",
                app->endereco, app->porta, app->latencia);
    }
    g_print("entregues=%" G_GUINT64_FORMAT "  perdidos=%" G_GUINT64_FORMAT " (%.2f%%)"
            "  atrasados=%" G_GUINT64_FORMAT "  jitter medio=%.1f ms\n",
            entregues, perdidos, total ? 100.0 * perdidos / total : 0.0,
            atrasados, jitter / 1e6);
    fflush(stdout);
}

static gboolean mostrar_estatisticas(gpointer dados)
{
    imprimir_estatisticas((App *)dados, FALSE);
    return G_SOURCE_CONTINUE;
}

static gboolean ao_receber_mensagem(GstBus *bus, GstMessage *msg, gpointer dados)
{
    App *app = dados;
    (void)bus;

    switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR: {
        GError *erro;
        gchar *detalhes;
        gst_message_parse_error(msg, &erro, &detalhes);
        g_printerr("ERRO em %s: %s\n", GST_OBJECT_NAME(msg->src), erro->message);
        if (g_strcmp0(GST_OBJECT_NAME(msg->src), "udp") == 0)
            g_printerr("Dica: a porta %d pode estar em uso por outro programa.\n", app->porta);
        g_error_free(erro);
        g_free(detalhes);
        g_main_loop_quit(app->loop);
        break;
    }
    case GST_MESSAGE_ELEMENT:
        if (gst_message_has_name(msg, "GstUDPSrcTimeout")) {
            g_print("AVISO: nenhum pacote recebido em %s:%d. "
                    "Verifique se o transmissor esta ativo, o IP/porta e o firewall.\n",
                    app->endereco, app->porta);
            fflush(stdout);
        }
        break;
    case GST_MESSAGE_EOS:
        g_main_loop_quit(app->loop);
        break;
    default:
        break;
    }
    return TRUE;
}

int main(int argc, char *argv[])
{
    int status = 1;
    App app = { 0 };
    app.endereco = NULL;
    app.porta    = G_MININT;
    app.latencia = G_MININT;

    gchar *config_path = NULL;
    gint   duracao     = G_MININT;

    GOptionContext *ctx      = NULL;
    GstElement     *pipeline = NULL;

    GOptionEntry opcoes[] = {
        { "porta",    'p', 0, G_OPTION_ARG_INT,      &app.porta,
          "Porta UDP de escuta (padrao 5000)", "N" },
        { "latencia", 'l', 0, G_OPTION_ARG_INT,      &app.latencia,
          "Latencia do rtpjitterbuffer em ms (padrao 200)", "MS" },
        { "endereco", 'b', 0, G_OPTION_ARG_STRING,   &app.endereco,
          "IP local de escuta (padrao 0.0.0.0 = todas as interfaces)", "IP" },
        { "config",   'c', 0, G_OPTION_ARG_FILENAME, &config_path,
          "Arquivo de configuracao .ini (secao [receptor])", "ARQ" },
        { "duracao",  'd', 0, G_OPTION_ARG_INT,      &duracao,
          "Tempo maximo de recepcao em segundos (0 = continuo)", "SEG" },
        { NULL, 0, 0, 0, NULL, NULL, NULL }
    };

    gst_init(&argc, &argv);

    ctx = g_option_context_new("[PORTA [LATENCIA_MS]] - recebe audio por RTP/UDP");
    g_option_context_add_main_entries(ctx, opcoes, NULL);
    GError *erro = NULL;
    if (!g_option_context_parse(ctx, &argc, &argv, &erro)) {
        g_printerr("ERRO nas opcoes: %s\n", erro->message);
        g_error_free(erro);
        goto cleanup;
    }

    if (argc > 3) {
        g_printerr("ERRO: argumentos posicionais em excesso. Use --help.\n");
        goto cleanup;
    }
    if (argc >= 2 && app.porta == G_MININT) {
        if (!parse_inteiro(argv[1], &app.porta)) {
            g_printerr("ERRO: porta posicional invalida: '%s'.\n", argv[1]);
            goto cleanup;
        }
    }
    if (argc == 3 && app.latencia == G_MININT) {
        if (!parse_inteiro(argv[2], &app.latencia)) {
            g_printerr("ERRO: latencia posicional invalida: '%s'.\n", argv[2]);
            goto cleanup;
        }
    }

    if (config_path != NULL) {
        GKeyFile *kf = g_key_file_new();
        if (!g_key_file_load_from_file(kf, config_path, G_KEY_FILE_NONE, &erro)) {
            g_printerr("ERRO ao ler configuracao '%s': %s\n", config_path, erro->message);
            g_error_free(erro);
            g_key_file_free(kf);
            goto cleanup;
        }
        gboolean ok_cfg =
            carregar_string_ini(kf, "receptor", "endereco", &app.endereco) &&
            carregar_int_ini(kf, "receptor", "porta", &app.porta) &&
            carregar_int_ini(kf, "receptor", "latencia", &app.latencia) &&
            carregar_int_ini(kf, "receptor", "duracao", &duracao);
        g_key_file_free(kf);
        if (!ok_cfg)
            goto cleanup;
    }

    if (app.endereco == NULL) {
        const gchar *env_bind = g_getenv("STREAM_BIND");
        if (env_bind != NULL && env_bind[0] != '\0')
            app.endereco = g_strstrip(g_strdup(env_bind));
    }
    if (app.porta == G_MININT) {
        const gchar *env_porta = g_getenv("STREAM_PORT");
        if (env_porta != NULL && env_porta[0] != '\0') {
            gchar *tmp = g_strstrip(g_strdup(env_porta));
            gboolean ok_int = parse_inteiro(tmp, &app.porta);
            g_free(tmp);
            if (!ok_int) {
                g_printerr("ERRO: valor invalido em STREAM_PORT: '%s'.\n", env_porta);
                goto cleanup;
            }
        }
    }
    if (app.latencia == G_MININT) {
        const gchar *env_lat = g_getenv("STREAM_LATENCY");
        if (env_lat != NULL && env_lat[0] != '\0') {
            gchar *tmp = g_strstrip(g_strdup(env_lat));
            gboolean ok_int = parse_inteiro(tmp, &app.latencia);
            g_free(tmp);
            if (!ok_int) {
                g_printerr("ERRO: valor invalido em STREAM_LATENCY: '%s'.\n", env_lat);
                goto cleanup;
            }
        }
    }

    if (app.endereco == NULL)
        app.endereco = g_strdup("0.0.0.0");
    if (app.porta == G_MININT)
        app.porta = 5000;
    if (app.latencia == G_MININT)
        app.latencia = 200;
    if (duracao == G_MININT)
        duracao = 0;

    if (app.endereco[0] == '\0' || app.porta < 1 || app.porta > 65535 ||
        app.latencia < 0 || duracao < 0) {
        g_printerr("ERRO: opcoes invalidas. Use --help.\n");
        goto cleanup;
    }

    pipeline = gst_pipeline_new("receptor");
    GstElement *udp   = criar("udpsrc", "udp");
    GstElement *jb    = criar("rtpjitterbuffer", "jitterbuffer");
    GstElement *depay = criar("rtpL16depay", "rtp");
    GstElement *conv  = criar("audioconvert", "conversor");
    GstElement *ream  = criar("audioresample", "reamostragem");
    GstElement *saida = criar("autoaudiosink", "saida");
    if (!pipeline || !udp || !jb || !depay || !conv || !ream || !saida)
        goto cleanup;
    app.jitterbuffer = jb;

    GstCaps *caps = gst_caps_from_string(
        "application/x-rtp, media=audio, clock-rate=48000, encoding-name=L16, "
        "encoding-params=1, channels=1, payload=96");
    g_object_set(udp,
                 "address", app.endereco,
                 "port", app.porta,
                 "caps", caps,
                 "reuse", FALSE,
                 "timeout", (guint64)(3 * GST_SECOND),
                 NULL);
    gst_caps_unref(caps);

    g_object_set(jb, "latency", (guint)app.latencia,
                 "do-lost", TRUE, NULL);

    gst_bin_add_many(GST_BIN(pipeline), udp, jb, depay, conv, ream, saida, NULL);
    if (!gst_element_link_many(udp, jb, depay, conv, ream, saida, NULL)) {
        g_printerr("ERRO: nao foi possivel ligar os elementos.\n");
        goto cleanup;
    }

    GstPad *pad = gst_element_get_static_pad(jb, "src");
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, sonda_perdas, NULL, NULL);
    gst_object_unref(pad);

    app.loop = g_main_loop_new(NULL, FALSE);
    GstBus *bus = gst_element_get_bus(pipeline);
    gst_bus_add_watch(bus, ao_receber_mensagem, &app);
    gst_object_unref(bus);

    signal(SIGINT, ao_receber_sinal);
#ifdef SIGTERM
    signal(SIGTERM, ao_receber_sinal);
#endif

    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        g_printerr("ERRO: a pipeline nao iniciou (porta em uso ou sem saida de audio?).\n");
        while (g_main_context_iteration(NULL, FALSE))
            ;
        goto cleanup;
    }

    g_print("Recebendo em %s:%d, latencia do rtpjitterbuffer = %d ms",
            app.endereco, app.porta, app.latencia);
    if (duracao > 0)
        g_print("  [duracao=%d s]", duracao);
    g_print("\nCtrl+C para encerrar.\n");
    fflush(stdout);

    g_timeout_add(1000, mostrar_estatisticas, &app);
    g_timeout_add(200, verificar_encerramento, app.loop);
    if (duracao > 0)
        g_timeout_add_seconds((guint)duracao, encerrar_por_tempo, app.loop);

    g_main_loop_run(app.loop);
    imprimir_estatisticas(&app, TRUE);
    status = 0;

cleanup:
    if (pipeline != NULL) {
        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
    }
    if (app.loop != NULL)
        g_main_loop_unref(app.loop);
    if (ctx != NULL)
        g_option_context_free(ctx);
    g_free(app.endereco);
    g_free(config_path);
    return status;
}
