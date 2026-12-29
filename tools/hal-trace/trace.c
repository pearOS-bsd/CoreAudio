// hal-trace: log the MIG messages between a process's CoreAudio and coreaudiod (ids 1010000..1010699), with their
// bytes and the out-of-line data.  Load with DYLD_INSERT_LIBRARIES; output to HALTRACE_FILE or stderr.
#include <mach/mach.h>
#include <mach/message.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *out(void) {
    static FILE *f;
    if (!f) {
        const char *path = getenv("HALTRACE_FILE");
        f = path ? fopen(path, "w") : stderr;
        if (!f) f = stderr;
    }
    return f;
}

static void hex(const char *indent, const unsigned char *p, size_t n) {
    if (n > 1024) n = 1024;
    for (size_t i = 0; i < n; i += 32) {
        fprintf(out(), "%s%04zx ", indent, i);
        for (size_t j = i; j < i + 32 && j < n; j++) fprintf(out(), "%02x%s", p[j], (j & 3) == 3 ? " " : "");
        fputc('\n', out());
    }
}

static void dump(const char *what, const mach_msg_header_t *m, size_t n) {
    flockfile(out());
    fprintf(out(), "%s id %d bits %#x size %u remote %#x local %#x\n", what, m->msgh_id, m->msgh_bits, m->msgh_size,
            m->msgh_remote_port, m->msgh_local_port);
    hex("  ", (const unsigned char *)m, n);
    if (m->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
        const mach_msg_body_t *body = (const mach_msg_body_t *)(m + 1);
        const unsigned char *d = (const unsigned char *)(body + 1);
        for (unsigned i = 0; i < body->msgh_descriptor_count; i++) {
            const mach_msg_type_descriptor_t *t = (const mach_msg_type_descriptor_t *)d;
            if (t->type == MACH_MSG_PORT_DESCRIPTOR) {
                const mach_msg_port_descriptor_t *p = (const mach_msg_port_descriptor_t *)d;
                fprintf(out(), "  desc port %#x disposition %u\n", p->name, p->disposition);
                d += sizeof *p;
            } else if (t->type == MACH_MSG_OOL_DESCRIPTOR || t->type == MACH_MSG_OOL_VOLATILE_DESCRIPTOR) {
                const mach_msg_ool_descriptor64_t *o = (const mach_msg_ool_descriptor64_t *)d;
                fprintf(out(), "  desc ool size %u copy %u\n", o->size, o->copy);
                if (o->address) hex("    ", (const unsigned char *)(uintptr_t)o->address, o->size);
                d += sizeof *o;
            } else {
                fprintf(out(), "  desc type %u\n", t->type);
                d += sizeof(mach_msg_ool_descriptor64_t);
            }
        }
    }
    fflush(out());
    funlockfile(out());
}

static int ours(mach_msg_id_t id) { return id >= 1010000 && id < 1010700; }

static mach_msg_return_t traced(mach_msg_header_t *msg, mach_msg_option_t option, mach_msg_size_t send_size,
                                mach_msg_size_t rcv_size, mach_port_name_t rcv_name, mach_msg_timeout_t timeout,
                                mach_port_name_t notify) {
    int sent = (option & MACH_SEND_MSG) && ours(msg->msgh_id);
    if (sent) dump("send", msg, send_size);
    mach_msg_return_t r = mach_msg(msg, option, send_size, rcv_size, rcv_name, timeout, notify);
    if (r == MACH_MSG_SUCCESS && (option & MACH_RCV_MSG) && ours(msg->msgh_id)) dump("recv", msg, msg->msgh_size);
    else if (sent && r != MACH_MSG_SUCCESS) fprintf(out(), "  mach_msg returned %#x\n", r);
    return r;
}

__attribute__((used, section("__DATA,__interpose"))) static struct { const void *new, *old; } interpose[] = {
    {(const void *)traced, (const void *)mach_msg},
};
