/*
 * include/kappara/io/model_req.h -- what a program writes to /dev/model
 *
 * Only when the machine computes the model itself (ADR-0007).  Each open file has a text
 * of its own, a list of tokens: /dev/model is a clone node (ADR-0015).  A write() is one
 * request, and read() then gives one answer.  The answer can take long: the machine computes
 * for one text at a time, and a request for another text waits for its turn.
 * cmd/devmodel.h is the program's side, uts/virt/virtio_model.c passes both on,
 * and ios/emu/model.c is the machine.
 *
 * Without that, read() says end of file.
 */
#ifndef KAPPARA_MODEL_REQ_H
#define KAPPARA_MODEL_REQ_H

#include <stdint.h>

#define MODEL_TOKENS	4	/* in one request */
#define MODEL_ROOM	2048	/* tokens of a text */

enum {
	MODEL_HELLO,	/* is anybody there? */
	MODEL_READ,	/* token[0..n) come at position `at`, and nothing after them */
	MODEL_NEXT,	/* what follows the token at position `at`?  And how likely is n? */
	MODEL_CLOSE,	/* from the kernel: forget this text.  No program reads the answer */
};

struct model_req {
	uint32_t op;
	uint32_t text;		/* whose; the kernel fills this in */
	int32_t  at, n;
	int32_t  token[MODEL_TOKENS];
};

struct model_ans {
	int32_t error;		/* 0: it worked */
	int32_t best;		/* the most likely token */
	float   score, wanted;	/* how likely this and token n are, as logarithms */
};

#endif
