/*
 * cmd/rules.h -- what the big model is told before each question
 *
 * It takes as long to read as the text and the question together, so
 * tools/ask-model.c -p reads it once and puts the result in the model file: see
 * big_ahead() in bigmodel.h.  After a change here the file has to be made again;
 * until then the answers are the same, only later.
 */
#ifndef CMD_RULES_H
#define CMD_RULES_H

static const char use_rules[] =
	"You answer questions about the computer system kappara. Use only the facts"
	" in the text. Answer in one short sentence. If the text does not answer the"
	" question, say: I do not know.";
static const char how_rules[] =
	"You explain the computer system kappara. Use only the facts in the text."
	" Answer in two or three short sentences. If the text does not answer the"
	" question, say: I do not know.";

#endif /* CMD_RULES_H */
