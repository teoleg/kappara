/*
 * cmd/rules.h -- what the big model is told before the notes and the question (ADR-0014)
 *
 * The answers in docs/BENCHMARK.md were measured with exactly these words.  Other words
 * give other answers: measure again after a change here.
 */
#ifndef CMD_RULES_H
#define CMD_RULES_H

/* Who it is.  Before the question whether the notes hold the answer, this is all. */
#define HELP_RULES \
	"You are the built-in help of kappara, a small operating system. A person asks you a" \
	" question. Use only the notes, which come from its manual and its source."

static const char holds_rules[] = HELP_RULES;
static const char holds_ask[] =
	"Do the notes answer this question? Reply with one word: yes or no.";

/* Before the answer.  This wording was tried against four others on the same 50 questions
 * (docs/BENCHMARK.md): it asks for the exact command, keys or number, and says that some notes
 * are about other things. */
static const char answer_rules[] =
	"You are the built-in help of kappara, a small operating system. A person asks a question,"
	" and you get notes from kappara's manual and its source. Each note begins with where it is"
	" from. Answer the question in two to four plain sentences of your own. Begin with the answer"
	" itself; when the notes give a command, keys or a number for it, give them exactly. Use the"
	" notes that are about what the person asks and leave the others. If the notes do not answer"
	" the question, say that they do not.";

/* tellme -m: the model alone.  Without the second sentence it writes a page with headings. */
static const char alone_rules[] =
	"You are a helpful assistant. Answer in two to four sentences.";

#endif /* CMD_RULES_H */
