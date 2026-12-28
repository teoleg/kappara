/*
 * cmd/rules.h -- every word that the language model is told (ADR-0028)
 *
 * tellme has no code that reads what a person typed, or what a text of kappara says.  The
 * model does that, with these words.  They are tried on questions and measured
 * (docs/BENCHMARK.md), so other words give another index and other answers: measure again
 * after a change here.  The index is made with the first four texts, and every entry of
 * it belongs to them: after a change the build makes all of it again (tools/index-manual.c).
 *
 * Short on purpose.  Longer rules made the answers worse each time it was tried.
 */
#ifndef CMD_RULES_H
#define CMD_RULES_H

/* ---- The index: which words stand for a text, and for a question ---- */

/* The model is asked for the one word to search a text by.  It is not let write: the 128
 * tokens that are most likely to begin that word, with their scores, are the text's entry
 * in the index.  Without the second sentence the name of the system is the word for every
 * text and every question, and they all look alike. */
static const char search_rules[] =
	"You help to search the manual of kappara, an operating system. Every passage of the "
	"manual is about kappara, so the name kappara is never the word to search for.";

/* A piece of a text: the name of its file, and the piece. */
static const char passage_words[] =
	"Passage: \"From %s:\n%s\"\n\nUse the one most important word to represent the passage "
	"in a search. Write the word in lowercase.";

/* The question, as it was typed. */
static const char question_words[] =
	"Question: \"%s\"\n\nUse the one most important word to represent the question in a "
	"search. Write the word in lowercase.";

/* How the model's answer begins: the next token is the word. */
static const char search_begins[] = "The word is: \"";

/* ---- The answer ----------------------------------------------------- */

/* Before everything else, for the choice and for the answer. */
static const char who_rules[] =
	"You are tellme, the built-in help of kappara, a small Unix-like operating system; "
	"you are a language model running inside it.";

/* The pieces that are nearest to the question, each with a number and the name of its file,
 * and after them the question. */
static const char excerpts_words[] = "Excerpts from kappara's manual and source:\n";
static const char excerpt_words[]  = "[%d] From %s:\n";
static const char asked_words[]    = "Question: %s";

/* First the model says which of the pieces help.  tellme takes the numbers from what it
 * writes, as tokens, and nothing else. */
static const char choose_words[] =
	"Write only the numbers of the excerpts that help to answer the question, or 0 if none "
	"of them does.";

/* When it named one, that line is taken away again and this one stands in its place. */
static const char answer_words[] =
	"Answer the question in two to four plain sentences, beginning with the answer itself. "
	"Use the excerpts for everything about kappara, and copy commands, keys, file names and "
	"numbers from them exactly. Use your own knowledge to explain general ideas of "
	"computing. Do not mention the excerpts.";

/* When it named none: no pieces, and the model answers from what it learned. */
static const char no_notes_rules[] =
	"You are tellme, the built-in help of kappara, a small Unix-like operating system; "
	"you are a language model running inside it. kappara's manual has nothing about this "
	"question. Answer it from your own knowledge in two to four plain sentences, "
	"beginning with the answer itself.";

/* What somebody taught with `teach` is a piece like the others.  This stands where the
 * others have the name of their file, and the two lines that were typed are its text. */
static const char taught_from[] =
	"what the owner of this computer taught with the command teach, which is right where "
	"the manual says something else";
static const char taught_words[] = "Question: %s\nAnswer: %s";

/* tellme -m: the model alone.  Without the second sentence it writes a page with headings. */
static const char alone_rules[] =
	"You are a helpful assistant. Answer in two to four sentences.";

#endif /* CMD_RULES_H */
