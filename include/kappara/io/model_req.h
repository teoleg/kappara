/*
 * include/kappara/io/model_req.h -- what a program says to /dev/model
 *
 * Only where the machine computes the model itself (ADR-0007).  Each open file has a text
 * of its own, a list of tokens: /dev/model is a clone node (ADR-0015).
 *
 * A request is a message of its own kind (ADR-0019).  Its control part is a struct
 * model_req, and it has no data part.  A program sends it with putmsg() and gets the
 * answer, a struct model_ans, with getmsg().  The answers come in the order of the
 * requests.  One can take long: the machine computes for one text at a time, and a request
 * for another text waits for its turn.
 *
 * cmd/devmodel.h is the program's side.  The module `model` (uts/os/io/modeldev.c) lets
 * only these requests through, one at a time for each open file, and answers a wrong one
 * itself.  The driver (uts/virt/virtio_model.c) gives them to the machine, and
 * ios/emu/model.c is the machine.
 *
 * The weights are not here.  They are mapped from /dev/weights.
 */
#ifndef KAPPARA_MODEL_REQ_H
#define KAPPARA_MODEL_REQ_H

#include <stdint.h>

#define VIRTIO_DEV_MODEL	0x4b41	/* "KA": not a number that virtio gave out */

#define MODEL_TOKENS	4	/* in one request */
#define MODEL_ROOM	4096	/* tokens of a text */
#define MODEL_LIKELY	128	/* of the most likely tokens can be asked for (ADR-0028) */

enum {
	MODEL_HELLO,	/* is anybody there? */
	MODEL_READ,	/* token[0..n) come at position `at`, and nothing after them */
	MODEL_NEXT,	/* what follows the token at position `at`?  And how likely is n? */
	MODEL_CLOSE,	/* from the driver: forget this text.  No program reads the answer */
	MODEL_TOP,	/* which token is the n-th most likely after the token at position `at`,
			 * n counted from 0 and below MODEL_LIKELY?  The answer has it in
			 * `best` and the model's own score for it in `score`, no logarithm.
			 * Tokens with the same score come in the order of their numbers.
			 * tellme asks MODEL_LIKELY times: these tokens are what a question
			 * and a text of kappara are compared by (ADR-0028).  After
			 * MODEL_CLOSE, so that the older kinds keep their numbers */
};

struct model_req {
	uint32_t op;
	uint32_t text;		/* whose; the driver fills this in */
	int32_t  at, n;
	int32_t  token[MODEL_TOKENS];
};

struct model_ans {
	int32_t error;		/* 0: it worked.  Else why not, a number of errno.h */
	int32_t best;		/* the most likely token */
	float   score, wanted;	/* how likely this and token n are, as logarithms */
				/* (MODEL_NEXT; see MODEL_TOP for what it puts here) */
};

/* The machine says why with the numbers of its own errno.h.  The kernel has these two,
 * which are the same in every Unix. */
#define MODEL_EIO	5	/* the machine gave no answer of the right size */
#define MODEL_EINVAL	22	/* this is no request: its size, its kind, or what it asks */

#endif
