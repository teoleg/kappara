/*
 * cmd/rules.h -- every word that the language model is told (ADR-0028, ADR-0029)
 *
 * tellme has no code that reads what a person typed, or what a text of kappara says.  The
 * model does that, with these words, the same for every question.  Whether an answer is
 * good the owner says, and no test (ADR-0029).  The index is made with the first four texts,
 * and every entry of it belongs to them: after a change the build makes all of it again
 * (tools/index-manual.c).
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

/* ---- The answer (ADR-0029) ------------------------------------------ */

/* Before everything else.  The pieces of kappara's texts that are nearest to the question
 * follow, as notes, and then the question as it was typed, in a turn of its own.  With the
 * question in the same turn as the texts the model wrote about the texts, whenever they had
 * nothing to do with the question.  The model meets this file as a piece of the source too:
 * "you are a language model running inside it", which stood here, came back in its answers. */
static const char tellme_rules[] =
	"You are tellme, a language model that runs inside kappara, a small Unix-like operating "
	"system, and is its built-in help. Answer every question, whether it is about kappara, "
	"about computers or about anything else. Begin with the answer itself, and then explain it "
	"well enough to understand it and to use it, with the commands to type when there are any. "
	"Write plain text, without Markdown. The notes below are about kappara and add to what you "
	"know already. What you say about kappara comes from them: copy commands, keys, file names "
	"and numbers from them exactly. Everything else you know yourself. Do not mention the "
	"notes.\n\n"
	"Notes about kappara, from its documents and its source code:\n\n";

/* After the last piece, right before the question.  The model meets this file and the pages
 * about tellme among its notes, and without these sentences it did what those say in place of
 * answering, or went on about kappara when the question was about the sky. */
static const char notes_end[] =
	"The notes end here. Now a person asks a question, which may have nothing to do with the "
	"notes. Answer it in full. When it is not about kappara, leave kappara out of the answer.";

/* A piece: its number, the name of its file, and after this its text. */
static const char excerpt_words[] = "[%d] From %s:\n";

/* What somebody taught with `teach` is a piece like the others.  This stands where the
 * others have the name of their file, and the two lines that were typed are its text. */
static const char taught_from[] =
	"what the owner of this computer taught with the command teach, which is right where "
	"the manual says something else";
static const char taught_words[] = "Question: %s\nAnswer: %s";

/* tellme -m: the model alone.  Without the second sentence it writes a page with headings. */
static const char alone_rules[] =
	"You are a helpful assistant. Write plain text, without Markdown.";

/* ---- Switched off by ADR-0029: PICKING in wording.h ------------------ */

/* Before everything else, for the choice and for the answer. */
static const char who_rules[] =
	"You are tellme, a language model that runs inside kappara, a small Unix-like operating "
	"system, and is its built-in help.";

/* What stood before the pieces, and the question after them. */
static const char excerpts_words[] = "Excerpts from kappara's manual and source:\n";
static const char asked_words[]    = "Question: %s";

/* First the model says which of the pieces help.  tellme takes the numbers from what it
 * writes, as tokens, and nothing else. */
static const char choose_words[] =
	"Write only the numbers of the excerpts that help to answer the question, or 0 if none "
	"of them does.";

/* When it named one, that line is taken away again and this one stands in its place. */
static const char answer_words[] =
	"Answer the question in plain text, beginning with the answer itself, and explain it. "
	"Use the excerpts for everything about kappara, and copy commands, keys, file names and "
	"numbers from them exactly. Use your own knowledge to explain general ideas of "
	"computing. Do not mention the excerpts.";

/* When it named none: no pieces, and the model answers from what it learned. */
static const char no_notes_rules[] =
	"You are tellme, a language model that runs inside kappara, a small Unix-like operating "
	"system, and is its built-in help. kappara's manual has nothing about this question. "
	"Answer it from your own knowledge in plain text, without Markdown. Begin with the "
	"answer itself, and then explain it well enough to understand it and to use it.";

#endif /* CMD_RULES_H */
