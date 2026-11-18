#include <errno.h>
#include <gst/gst.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DOUBLE_NAO_DEFINIDO (-1e300)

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
        g_print("\nEncerrando transmissor...\n");
        fflush(stdout);
        g_main_loop_quit(loop);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean encerrar_por_tempo(gpointer dados)
{
    GMainLoop *loop = dados;
    g_print("\nDuracao maxima atingida. Encerrando transmissor...\n");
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

static gboolean carregar_double_ini(GKeyFile *kf, const char *grupo,
                                    const char *chave, gdouble *destino)
{
    GError *err = NULL;
    gdouble val;

    if (*destino >= -1e299 || !g_key_file_has_group(kf, grupo) ||
        !g_key_file_has_key(kf, grupo, chave, NULL))
        return TRUE;

    val = g_key_file_get_double(kf, grupo, chave, &err);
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

static gboolean ao_receber_mensagem(GstBus *bus, GstMessage *msg, gpointer dados)
{
    GMainLoop *loop = dados;
    (void)bus;

    switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR: {
        GError *erro;
        gchar *detalhes;
        gst_message_parse_error(msg, &erro, &detalhes);
        g_printerr("ERRO em %s: %s\n", GST_OBJECT_NAME(msg->src), erro->message);
        g_error_free(erro);
        g_free(detalhes);
        g_main_loop_quit(loop);
        break;
    }
    case GST_MESSAGE_EOS:
        g_print("Fim do fluxo.\n");
        fflush(stdout);
        g_main_loop_quit(loop);
        break;
    default:
        break;
    }
    return TRUE;
}

int main(int argc, char *argv[])
{
    int status = 1;
    gchar   *host        = NULL;
    gint     porta       = G_MININT;
    gchar   *fonte       = NULL;
    gchar   *config_path = NULL;
    gdouble  perda       = DOUBLE_NAO_DEFINIDO;
    gint     atraso      = G_MININT;
    gint     duracao     = G_MININT;

    GOptionContext *ctx      = NULL;
    GstElement     *pipeline = NULL;
    GMainLoop      *loop     = NULL;

    GOptionEntry opcoes[] = {
        { "host",    'H', 0, G_OPTION_ARG_STRING,   &host,
          "IP ou hostname do receptor (obrigatorio; sem padrao fixo)", "IP" },
        { "porta",   'p', 0, G_OPTION_ARG_INT,      &porta,
          "Porta UDP de destino (padrao 5000)", "N" },
        { "fonte",   'f', 0, G_OPTION_ARG_STRING,   &fonte,
          "Origem do audio: microfone ou teste (padrao teste)", "TIPO" },
        { "config",  'c', 0, G_OPTION_ARG_FILENAME, &config_path,
          "Arquivo de configuracao .ini (secao [transmissor])", "ARQ" },
        { "perda",    0,  0, G_OPTION_ARG_DOUBLE,   &perda,
          "Rede simulada: porcentagem de pacotes descartados (0-100)", "PCT" },
        { "atraso",   0,  0, G_OPTION_ARG_INT,      &atraso,
          "Rede simulada: atraso aleatorio de 0 a N ms", "MS" },
        { "duracao", 'd', 0, G_OPTION_ARG_INT,      &duracao,
          "Tempo maximo de transmissao em segundos (0 = continuo)", "SEG" },
        { NULL, 0, 0, 0, NULL, NULL, NULL }
    };

    gst_init(&argc, &argv);

    ctx = g_option_context_new("[IP_DESTINO [PORTA]] - envia audio por RTP/UDP");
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
    if (argc >= 2 && host == NULL)
        host = g_strdup(argv[1]);
    if (argc == 3 && porta == G_MININT) {
        if (!parse_inteiro(argv[2], &porta)) {
            g_printerr("ERRO: porta posicional invalida: '%s'.\n", argv[2]);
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
            carregar_string_ini(kf, "transmissor", "host", &host) &&
            carregar_int_ini(kf, "transmissor", "porta", &porta) &&
            carregar_string_ini(kf, "transmissor", "fonte", &fonte) &&
            carregar_double_ini(kf, "transmissor", "perda", &perda) &&
            carregar_int_ini(kf, "transmissor", "atraso", &atraso) &&
            carregar_int_ini(kf, "transmissor", "duracao", &duracao);
        g_key_file_free(kf);
        if (!ok_cfg)
            goto cleanup;
    }

    if (host == NULL) {
        const gchar *env_host = g_getenv("STREAM_HOST");
        if (env_host != NULL && env_host[0] != '\0')
            host = g_strstrip(g_strdup(env_host));
    }
    if (porta == G_MININT) {
        const gchar *env_porta = g_getenv("STREAM_PORT");
        if (env_porta != NULL && env_porta[0] != '\0') {
            gchar *tmp = g_strstrip(g_strdup(env_porta));
            gboolean ok_int = parse_inteiro(tmp, &porta);
            g_free(tmp);
            if (!ok_int) {
                g_printerr("ERRO: valor invalido em STREAM_PORT: '%s'.\n", env_porta);
                goto cleanup;
            }
        }
    }

    if (porta == G_MININT)
        porta = 5000;
    if (fonte == NULL)
        fonte = g_strdup("teste");
    if (perda < -1e299)
        perda = 0.0;
    if (atraso == G_MININT)
        atraso = 0;
    if (duracao == G_MININT)
        duracao = 0;

    if (host == NULL || host[0] == '\0') {
        g_printerr("ERRO: informe o IP de destino com --host <IP>, argumento posicional, "
                   "--config <arq> ou STREAM_HOST.\n"
                   "Exemplo: ./transmissor --host 192.168.10.2 --porta 5000 --fonte microfone\n"
                   "Use --help para ver todas as opcoes.\n");
        goto cleanup;
    }

    if (porta < 1 || porta > 65535 || perda < 0.0 || perda > 100.0 ||
        atraso < 0 || duracao < 0 ||
        (strcmp(fonte, "teste") != 0 && strcmp(fonte, "microfone") != 0)) {
        g_printerr("ERRO: opcoes invalidas. Use --help.\n");
        goto cleanup;
    }

    gboolean rede_simulada = perda > 0.0 || atraso > 0;

    pipeline = gst_pipeline_new("transmissor");
    GstElement *src    = strcmp(fonte, "microfone") == 0
                         ? criar("autoaudiosrc", "fonte")
                         : criar("audiotestsrc", "fonte");
    GstElement *conv   = criar("audioconvert", "conversor");
    GstElement *ream   = criar("audioresample", "reamostragem");
    GstElement *filtro = criar("capsfilter", "formato");
    GstElement *pay    = criar("rtpL16pay", "rtp");
    GstElement *netsim = rede_simulada ? criar("netsim", "rede-simulada") : NULL;
    GstElement *udp    = criar("udpsink", "udp");

    if (!pipeline || !src || !conv || !ream || !filtro || !pay || !udp ||
        (rede_simulada && !netsim))
        goto cleanup;

    if (strcmp(fonte, "teste") == 0)
        g_object_set(src, "is-live", TRUE, "freq", 440.0,
                     "samplesperbuffer", 480, NULL);

    GstCaps *caps = gst_caps_from_string(
        "audio/x-raw, format=S16BE, layout=interleaved, rate=48000, channels=1");
    g_object_set(filtro, "caps", caps, NULL);
    gst_caps_unref(caps);

    g_object_set(pay, "pt", 96,
                 "min-ptime", (gint64)(10 * GST_MSECOND),
                 "max-ptime", (gint64)(10 * GST_MSECOND), NULL);

    if (netsim)
        g_object_set(netsim,
                     "drop-probability",  (gfloat)(perda / 100.0),
                     "delay-probability", (gfloat)(atraso > 0 ? 1.0 : 0.0),
                     "min-delay", 0, "max-delay", atraso, NULL);

    g_object_set(udp, "host", host, "port", porta, "sync", FALSE, NULL);

    gst_bin_add_many(GST_BIN(pipeline), src, conv, ream, filtro, pay, udp, NULL);
    gboolean ok = gst_element_link_many(src, conv, ream, filtro, pay, NULL);
    if (netsim) {
        gst_bin_add(GST_BIN(pipeline), netsim);
        ok = ok && gst_element_link_many(pay, netsim, udp, NULL);
    } else {
        ok = ok && gst_element_link(pay, udp);
    }
    if (!ok) {
        g_printerr("ERRO: nao foi possivel ligar os elementos.\n");
        goto cleanup;
    }

    loop = g_main_loop_new(NULL, FALSE);
    GstBus *bus = gst_element_get_bus(pipeline);
    gst_bus_add_watch(bus, ao_receber_mensagem, loop);
    gst_object_unref(bus);

    signal(SIGINT, ao_receber_sinal);
#ifdef SIGTERM
    signal(SIGTERM, ao_receber_sinal);
#endif

    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        g_printerr("ERRO: a pipeline nao iniciou (microfone disponivel?).\n");
        goto cleanup;
    }

    g_timeout_add(200, verificar_encerramento, loop);
    if (duracao > 0)
        g_timeout_add_seconds((guint)duracao, encerrar_por_tempo, loop);

    g_print("Transmitindo (%s) para %s:%d [RTP L16 48 kHz mono, pt=96, 10 ms/pacote]",
            fonte, host, porta);
    if (rede_simulada)
        g_print("  [rede simulada: perda %.1f%%, atraso 0-%d ms]", perda, atraso);
    if (duracao > 0)
        g_print("  [duracao=%d s]", duracao);
    g_print("\nCtrl+C para encerrar.\n");
    fflush(stdout);

    g_main_loop_run(loop);
    status = 0;

cleanup:
    if (pipeline != NULL) {
        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
    }
    if (loop != NULL)
        g_main_loop_unref(loop);
    if (ctx != NULL)
        g_option_context_free(ctx);
    g_free(host);
    g_free(fonte);
    g_free(config_path);
    return status;
}
