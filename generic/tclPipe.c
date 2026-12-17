/*
 * tclPipe.c --
 *
 *	This file contains the generic portion of the command channel driver
 *	as well as various utility routines used in managing subprocesses.
 *
 * Copyright © 1997 Sun Microsystems, Inc.
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclInt.h"
#include "tclTypes.h"		/* TIP 1 : the heads of the words */

/*
 * A linked list of the following structures is used to keep track of child
 * processes that have been detached but haven't exited yet, so we can make
 * sure that they're properly "reaped" (officially waited for) and don't lie
 * around as zombies cluttering the system.
 */

typedef struct Detached {
    Tcl_Pid pid;		/* Id of process that's been detached but
				 * isn't known to have exited. */
    struct Detached *nextPtr;	/* Next in list of all detached processes. */
} Detached;

static Detached *detList = NULL;/* List of all detached proceses. */
TCL_DECLARE_MUTEX(pipeMutex)	/* Guard access to detList. */

/*
 * Declarations for local functions defined in this file:
 */

static TclFile		FileForRedirect(Tcl_Interp *interp, const char *spec,
			    int atOk, const char *arg, const char *nextArg,
			    int flags, int *skipPtr, int *closePtr,
			    int *releasePtr);

/*
 *----------------------------------------------------------------------
 *
 * FileForRedirect --
 *
 *	This function does much of the work of parsing redirection operators.
 *	It handles "@" if specified and allowed, and a file name, and opens
 *	the file if necessary.
 *
 * Results:
 *	The return value is the descriptor number for the file. If an error
 *	occurs then NULL is returned and an error message is left in the
 *	interp's result. Several arguments are side-effected; see the argument
 *	list below for details.
 *
 * Side effects:
 *	None.
 *
 *----------------------------------------------------------------------
 */

static TclFile
FileForRedirect(
    Tcl_Interp *interp,		/* Interpreter to use for error reporting. */
    const char *spec,		/* Points to character just after redirection
				 * character. */
    int atOK,			/* Non-zero means that '@' notation can be
				 * used to specify a channel, zero means that
				 * it isn't. */
    const char *arg,		/* Pointer to entire argument containing spec:
				 * used for error reporting. */
    const char *nextArg,	/* Next argument in argc/argv array, if needed
				 * for file name or channel name. May be
				 * NULL. */
    int flags,			/* Flags to use for opening file or to specify
				 * mode for channel. */
    int *skipPtr,		/* Filled with 1 if redirection target was in
				 * spec, 2 if it was in nextArg. */
    int *closePtr,		/* Filled with one if the caller should close
				 * the file when done with it, zero
				 * otherwise. */
    int *releasePtr)
{
    int writing = (flags & O_WRONLY);
    Tcl_Channel chan;
    TclFile file;

    *skipPtr = 1;
    if ((atOK != 0) && (*spec == '@')) {
	spec++;
	if (*spec == '\0') {
	    spec = nextArg;
	    if (spec == NULL) {
		goto badLastArg;
	    }
	    *skipPtr = 2;
	}
	chan = Tcl_GetChannel(interp, spec, NULL);
	if (chan == (Tcl_Channel) NULL) {
	    return NULL;
	}
	file = TclpMakeFile(chan, writing ? TCL_WRITABLE : TCL_READABLE);
	if (file == NULL) {
	    Tcl_Obj *msg;

	    Tcl_GetChannelError(chan, &msg);
	    if (msg) {
		Tcl_SetObjResult(interp, msg);
	    } else {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"channel \"%s\" wasn't opened for %s",
			Tcl_GetChannelName(chan),
			((writing) ? "writing" : "reading")));
		Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
			"BADCHAN", (char *)NULL);
	    }
	    return NULL;
	}
	*releasePtr = 1;
	if (writing) {
	    /*
	     * Be sure to flush output to the file, so that anything written
	     * by the child appears after stuff we've already written.
	     */

	    Tcl_Flush(chan);
	}
    } else {
	const char *name;
	Tcl_DString nameString;

	if (*spec == '\0') {
	    spec = nextArg;
	    if (spec == NULL) {
		goto badLastArg;
	    }
	    *skipPtr = 2;
	}
	name = Tcl_TranslateFileName(interp, spec, &nameString);
	if (name == NULL) {
	    return NULL;
	}
	file = TclpOpenFile(name, flags);
	Tcl_DStringFree(&nameString);
	if (file == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "couldn't %s file \"%s\": %s",
		    (writing ? "write" : "read"), spec,
		    Tcl_PosixError(interp)));
	    return NULL;
	}
	*closePtr = 1;
    }
    return file;

  badLastArg:
    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
	    "can't specify \"%s\" as last word in command", arg));
    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC", "SYNTAX", (char *)NULL);
    return NULL;
}

/*
 *----------------------------------------------------------------------
 *
 * Tcl_DetachPids --
 *
 *	This function is called to indicate that one or more child processes
 *	have been placed in background and will never be waited for; they
 *	should eventually be reaped by Tcl_ReapDetachedProcs.
 *
 * Results:
 *	None.
 *
 * Side effects:
 *	None.
 *
 *----------------------------------------------------------------------
 */

void
Tcl_DetachPids(
    Tcl_Size numPids,		/* Number of pids to detach: gives size of
				 * array pointed to by pidPtr. */
    Tcl_Pid *pidPtr)		/* Array of pids to detach. */
{
    Detached *detPtr;
    Tcl_Size i;

    Tcl_MutexLock(&pipeMutex);
    for (i = 0; i < numPids; i++) {
	detPtr = (Detached *)Tcl_Alloc(sizeof(Detached));
	detPtr->pid = pidPtr[i];
	detPtr->nextPtr = detList;
	detList = detPtr;
    }
    Tcl_MutexUnlock(&pipeMutex);

}

/*
 *----------------------------------------------------------------------
 *
 * Tcl_ReapDetachedProcs --
 *
 *	This function checks to see if any detached processes have exited and,
 *	if so, it "reaps" them by officially waiting on them. It should be
 *	called "occasionally" to make sure that all detached processes are
 *	eventually reaped.
 *
 * Results:
 *	None.
 *
 * Side effects:
 *	Processes are waited on, so that they can be reaped by the system.
 *
 *----------------------------------------------------------------------
 */

void
Tcl_ReapDetachedProcs(void)
{
    Detached *detPtr;
    Detached *nextPtr, *prevPtr;
    int status, code;

    Tcl_MutexLock(&pipeMutex);
    for (detPtr = detList, prevPtr = NULL; detPtr != NULL; ) {
	status = TclProcessWait(detPtr->pid, WNOHANG, &code, NULL, NULL);
	if (status == TCL_PROCESS_UNCHANGED || (status == TCL_PROCESS_ERROR
		&& code != ECHILD)) {
	    prevPtr = detPtr;
	    detPtr = detPtr->nextPtr;
	    continue;
	}
	nextPtr = detPtr->nextPtr;
	if (prevPtr == NULL) {
	    detList = detPtr->nextPtr;
	} else {
	    prevPtr->nextPtr = detPtr->nextPtr;
	}
	Tcl_Free(detPtr);
	detPtr = nextPtr;
    }
    Tcl_MutexUnlock(&pipeMutex);
}

/*
 *----------------------------------------------------------------------
 *
 * TclCleanupChildren --
 *
 *	This is a utility function used to wait for child processes to exit,
 *	record information about abnormal exits, and then collect any stderr
 *	output generated by them.
 *
 * Results:
 *	The return value is a standard Tcl result. If anything at weird
 *	happened with the child processes, TCL_ERROR is returned and a message
 *	is left in the interp's result.
 *
 * Side effects:
 *	If the last character of the interp's result is a newline, then it is
 *	removed unless keepNewline is non-zero. File errorId gets closed, and
 *	pidPtr is freed back to the storage allocator.
 *
 *----------------------------------------------------------------------
 */

int
TclCleanupChildren(
    Tcl_Interp *interp,		/* Used for error messages. */
    Tcl_Size numPids,		/* Number of entries in pidPtr array. */
    Tcl_Pid *pidPtr,		/* Array of process ids of children. */
    Tcl_Channel errorChan)	/* Channel for file containing stderr output
				 * from pipeline. NULL means there isn't any
				 * stderr output. */
{
    int result = TCL_OK;
    int code, abnormalExit, anyErrorInfo;
    TclProcessWaitStatus waitStatus;
    Tcl_Size i;
    Tcl_Obj *msg, *error;

    abnormalExit = 0;
    for (i = 0; i < numPids; i++) {
	waitStatus = TclProcessWait(pidPtr[i], 0, &code, &msg, &error);
	if (waitStatus == TCL_PROCESS_ERROR) {
	    result = TCL_ERROR;
	    if (interp != NULL) {
		Tcl_SetObjErrorCode(interp, error);
		Tcl_SetObjResult(interp, msg);
	    }
	    Tcl_DecrRefCount(error);
	    Tcl_DecrRefCount(msg);
	    continue;
	}

	/*
	 * Create error messages for unusual process exits. An extra newline
	 * gets appended to each error message, but it gets removed below (in
	 * the same fashion that an extra newline in the command's output is
	 * removed).
	 */

	if (waitStatus != TCL_PROCESS_EXITED || code != 0) {
	    result = TCL_ERROR;
	    if (waitStatus == TCL_PROCESS_EXITED) {
		if (interp != NULL) {
		    Tcl_SetObjErrorCode(interp, error);
		}
		abnormalExit = 1;
	    } else if (interp != NULL) {
		Tcl_SetObjErrorCode(interp, error);
		Tcl_SetObjResult(interp, msg);
	    }
	    Tcl_DecrRefCount(error);
	    Tcl_DecrRefCount(msg);
	}
    }

    /*
     * Read the standard error file. If there's anything there, then return an
     * error and add the file's contents to the result string.
     */

    anyErrorInfo = 0;
    if (errorChan != NULL) {
	/*
	 * Make sure we start at the beginning of the file.
	 */

	if (interp != NULL) {
	    int count;
	    Tcl_Obj *objPtr;

	    Tcl_Seek(errorChan, 0, SEEK_SET);
	    TclNewObj(objPtr);
	    count = Tcl_ReadChars(errorChan, objPtr, TCL_INDEX_NONE, 0);
	    if (count == -1) {
		result = TCL_ERROR;
		Tcl_DecrRefCount(objPtr);
		Tcl_ResetResult(interp);
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"error reading stderr output file: %s",
			Tcl_PosixError(interp)));
	    } else if (count > 0) {
		anyErrorInfo = 1;
		Tcl_SetObjResult(interp, objPtr);
		result = TCL_ERROR;
	    } else {
		Tcl_DecrRefCount(objPtr);
	    }
	}
	Tcl_CloseEx(NULL, errorChan, 0);
    }

    /*
     * If a child exited abnormally but didn't output any error information at
     * all, generate an error message here.
     */

    if ((abnormalExit != 0) && (anyErrorInfo == 0) && (interp != NULL)) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"child process exited abnormally", -1));
    }
    return result;
}

/*
 * The plumbing of a pipeline, read either from the strings of argv (the
 * historical syntax: ClassicRedirections) or from the heads of the words
 * (TIP 1 § 4: StrictRedirections). The files are opened while reading; the
 * processes are created by PipeRun, stage by stage.
 */

typedef struct {
    const char *inputLiteral;	/* If non-NULL, data (<<) for the first
				 * process. */
    TclFile inputFile;		/* Input of the first process; NULL : not
				 * given yet. */
    int inputClose;		/* Non-zero : close inputFile at the end. */
    int inputRelease;		/* Non-zero : release inputFile at the end. */
    TclFile outputFile;		/* Output of the last process. */
    int outputClose;
    int outputRelease;
    TclFile errorFile;		/* Error output of all processes. */
    int errorClose;
    int errorRelease;
    int errorToOutput;		/* 2 : stderr joins the output (2>@1). */
    Tcl_Obj *inputObj;		/* {<<(enc=X)}, {<<(binary)} : the text, */
    Tcl_Encoding inputEncoding;	/* its encoding (NULL : system), */
    int inputBinary;		/* or its bytes (TIP 1 § 4.3). */
} PipeIO;

typedef struct {
    Tcl_Size first;		/* Index of the program in argv. */
    Tcl_Size count;		/* Number of words, program included. */
    int joinError;		/* |& : its stderr goes into the pipe too. */
} PipeStage;

/*
 * The heads read by the strict syntax (TIP 1 § 4.3), in the order of the
 * enum below; also the prepositions admitted by exec.
 */

const char *const TclPipeHeads[] = {
    "|", "|&", "<", "<<", "<@", ">", ">>", ">@", ">&", ">>&", ">&@",
    "2>", "2>>", "2>@", "\"", "%", "%%", "-raw", NULL
};
enum PipeHeads {
    PH_BAR, PH_BARERR, PH_IN, PH_INLIT, PH_INCHAN, PH_OUT, PH_APPEND,
    PH_OUTCHAN, PH_OUTERR, PH_APPENDERR, PH_OUTERRCHAN, PH_ERR, PH_ERRAPPEND,
    PH_ERRCHAN,
    PH_QUOTE,			/* {"}word, for the Windows command line */
    PH_GLOB,			/* {%}pattern: the file names, expanded by
				 * exec before the pipeline is read */
    PH_ENV, PH_RAW		/* {%%}NAME, {-raw}text: for the Windows
				 * command line (TIP 1 § 4.4) */
};

/*
 * The arguments with a head ({"}word, {%%}NAME, {-raw}text) : checked before
 * anything is opened. On Unix a program receives an array : {"} is plain
 * data, {%%} and {-raw} have no meaning.
 */

static int
ArgumentHead(
    Tcl_Interp *interp,
    int k,
    const char *text)
{
    const char *msg = NULL;

    switch (k) {
    case PH_QUOTE:
	if (strchr(text, '"') != NULL) {
	    msg = "{\"}: the word contains a quote (use {-raw})";
	} else if (*text != '\0' && text[strlen(text) - 1] == '\\') {
	    msg = "{\"}: the word ends with a backslash (use {-raw})";
	}
	break;
    case PH_ENV:
#ifndef _WIN32
	msg = "{%%}: only for a batch file (.bat, .cmd)";
#else
	if (*text == '\0' || strpbrk(text, "%\"&|<>^ \t\r\n") != NULL) {
	    msg = "{%%}: a variable name, without % \" & | < > ^ or blanks";
	}
#endif
	break;
    case PH_RAW:
#ifndef _WIN32
	msg = "{-raw}: only on Windows (a command line)";
#endif
	break;
    }
    if (msg != NULL) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(msg, -1));
	Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC", "PIPESYNTAX",
		(char *)NULL);
	return TCL_ERROR;
    }
    return TCL_OK;
}

static void
PipeIOFree(
    PipeIO *io)
{
    if (io->inputObj != NULL) {
	Tcl_DecrRefCount(io->inputObj);
	io->inputObj = NULL;
    }
    if (io->inputEncoding != NULL) {
	Tcl_FreeEncoding(io->inputEncoding);
	io->inputEncoding = NULL;
    }
    if (io->inputClose) {
	TclpCloseFile(io->inputFile);
    } else if (io->inputRelease) {
	TclpReleaseFile(io->inputFile);
    }
    if (io->outputClose) {
	TclpCloseFile(io->outputFile);
    } else if (io->outputRelease) {
	TclpReleaseFile(io->outputFile);
    }
    if (io->errorClose) {
	TclpCloseFile(io->errorFile);
    } else if (io->errorRelease) {
	TclpReleaseFile(io->errorFile);
    }
}

/*
 *----------------------------------------------------------------------
 *
 * ClassicRedirections --
 *
 *	The first pass of the historical syntax: processes the redirection
 *	arguments (<, <<, >, 2>, ...) wherever they are, opens their files
 *	and removes them from argv. The "|" arguments stay: ClassicStages
 *	cuts on them.
 *
 * Results:
 *	TCL_OK or TCL_ERROR (message in interp; the files already opened
 *	are in *io).
 *
 *----------------------------------------------------------------------
 */

static int
ClassicRedirections(
    Tcl_Interp *interp,
    Tcl_Size *argcPtr,
    const char **argv,
    PipeIO *io)
{
    const char *p;
    const char *nextArg;
    int skip, atOK, flags, needCmd, errorToOutput = 0;
    Tcl_Size i, j, lastBar;

    /*
     * Scan through all the arguments to figure out the structure of the
     * pipeline. Process all of the input and output redirection arguments
     * and remove them from the argument list in the pipeline. Don't remove
     * the "|" arguments because they'll be used by ClassicStages to separate
     * the individual child processes. Cannot start the child processes in
     * this pass because the redirection symbols may appear anywhere in the
     * command line - e.g., the '<' that specifies the input to the entire
     * pipe may appear at the very end of the argument list.
     */

    lastBar = -1;
    needCmd = 1;
    for (i = 0; i < *argcPtr; i++) {
	errorToOutput = 0;
	skip = 0;
	p = argv[i];
	switch (*p++) {
	case '|':
	    if (*p == '&') {
		p++;
	    }
	    if (*p == '\0') {
		if ((i == (lastBar + 1)) || (i == (*argcPtr - 1))) {
		    Tcl_SetObjResult(interp, Tcl_NewStringObj(
			    "illegal use of | or |& in command", -1));
		    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
			    "PIPESYNTAX", (char *)NULL);
		    return TCL_ERROR;
		}
	    }
	    lastBar = i;
	    needCmd = 1;
	    break;

	case '<':
	    if (io->inputClose != 0) {
		io->inputClose = 0;
		TclpCloseFile(io->inputFile);
	    }
	    if (io->inputRelease != 0) {
		io->inputRelease = 0;
		TclpReleaseFile(io->inputFile);
	    }
	    if (*p == '<') {
		io->inputFile = NULL;
		io->inputLiteral = p + 1;
		skip = 1;
		if (*io->inputLiteral == '\0') {
		    io->inputLiteral = ((i + 1) == *argcPtr) ? NULL : argv[i + 1];
		    if (io->inputLiteral == NULL) {
			Tcl_SetObjResult(interp, Tcl_ObjPrintf(
				"can't specify \"%s\" as last word in command",
				argv[i]));
			Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
				"PIPESYNTAX", (char *)NULL);
			return TCL_ERROR;
		    }
		    skip = 2;
		}
	    } else {
		nextArg = ((i + 1) == *argcPtr) ? NULL : argv[i + 1];
		io->inputLiteral = NULL;
		io->inputFile = FileForRedirect(interp, p, 1, argv[i], nextArg,
			O_RDONLY, &skip, &io->inputClose, &io->inputRelease);
		if (io->inputFile == NULL) {
		    return TCL_ERROR;
		}
	    }
	    break;

	case '>':
	    atOK = 1;
	    flags = O_WRONLY | O_CREAT | O_TRUNC;
	    if (*p == '>') {
		p++;
		atOK = 0;

		/*
		 * Note that the O_APPEND flag only has an effect on POSIX
		 * platforms. On Windows, we just have to carry on regardless.
		 */

		flags = O_WRONLY | O_CREAT | O_APPEND;
	    }
	    if (*p == '&') {
		if (io->errorClose != 0) {
		    io->errorClose = 0;
		    TclpCloseFile(io->errorFile);
		}
		errorToOutput = 1;
		p++;
	    }

	    /*
	     * Close the old output file, but only if the error file is not
	     * also using it.
	     */

	    if (io->outputClose != 0) {
		io->outputClose = 0;
		if (io->errorFile == io->outputFile) {
		    io->errorClose = 1;
		} else {
		    TclpCloseFile(io->outputFile);
		}
	    }
	    if (io->outputRelease != 0) {
		io->outputRelease = 0;
		if (io->errorFile == io->outputFile) {
		    io->errorRelease = 1;
		} else {
		    TclpReleaseFile(io->outputFile);
		}
	    }
	    nextArg = ((i + 1) == *argcPtr) ? NULL : argv[i + 1];
	    io->outputFile = FileForRedirect(interp, p, atOK, argv[i], nextArg,
		    flags, &skip, &io->outputClose, &io->outputRelease);
	    if (io->outputFile == NULL) {
		return TCL_ERROR;
	    }
	    if (errorToOutput) {
		if (io->errorClose != 0) {
		    io->errorClose = 0;
		    TclpCloseFile(io->errorFile);
		}
		if (io->errorRelease != 0) {
		    io->errorRelease = 0;
		    TclpReleaseFile(io->errorFile);
		}
		io->errorFile = io->outputFile;
	    }
	    break;

	case '2':
	    if (*p != '>') {
		break;
	    }
	    p++;
	    atOK = 1;
	    flags = O_WRONLY | O_CREAT | O_TRUNC;
	    if (*p == '>') {
		p++;
		atOK = 0;

		/*
		 * Note that the O_APPEND flag only has an effect on POSIX
		 * platforms. On Windows, we just have to carry on regardless.
		 */

		flags = O_WRONLY | O_CREAT | O_APPEND;
	    }
	    if (io->errorClose != 0) {
		io->errorClose = 0;
		TclpCloseFile(io->errorFile);
	    }
	    if (io->errorRelease != 0) {
		io->errorRelease = 0;
		TclpReleaseFile(io->errorFile);
	    }
	    if (atOK && p[0] == '@' && p[1] == '1' && p[2] == '\0') {
		/*
		 * Special case handling of 2>@1 to redirect stderr to the
		 * exec/open output pipe as well. This is meant for the end of
		 * the command string, otherwise use |& between commands.
		 */

		if (i != *argcPtr-1) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			    "must specify \"%s\" as last word in command",
			    argv[i]));
		    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
			    "PIPESYNTAX", (char *)NULL);
		    return TCL_ERROR;
		}
		io->errorFile = io->outputFile;
		errorToOutput = 2;
		skip = 1;
	    } else {
		nextArg = ((i + 1) == *argcPtr) ? NULL : argv[i + 1];
		io->errorFile = FileForRedirect(interp, p, atOK, argv[i],
			nextArg, flags, &skip, &io->errorClose, &io->errorRelease);
		if (io->errorFile == NULL) {
		    return TCL_ERROR;
		}
	    }
	    break;

	default:
	    /*
	     * Got a command word, not a redirection.
	     */

	    needCmd = 0;
	    break;
	}

	if (skip != 0) {
	    for (j = i + skip; j < *argcPtr; j++) {
		argv[j - skip] = argv[j];
	    }
	    *argcPtr -= skip;
	    i -= 1;
	}
    }

    if (needCmd) {
	/*
	 * We had a bar followed only by redirections.
	 */

	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"illegal use of | or |& in command", -1));
	Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC", "PIPESYNTAX",
		(char *)NULL);
	return TCL_ERROR;
    }

    io->errorToOutput = errorToOutput;
    return TCL_OK;
}

/*
 * The stages of the historical syntax: cut on the "|" and "|&" arguments,
 * which become the NULL ending each stage.
 */

static Tcl_Size
ClassicStages(
    Tcl_Size argc,
    const char **argv,
    PipeStage *stages)
{
    Tcl_Size i, lastArg, n = 0;

    for (i = 0; i < argc; i = lastArg + 1) {
	int joinThisError = 0;

	for (lastArg = i; lastArg < argc; lastArg++) {
	    if (argv[lastArg][0] != '|') {
		continue;
	    }
	    if (argv[lastArg][1] == '\0') {
		break;
	    }
	    if ((argv[lastArg][1] == '&') && (argv[lastArg][2] == '\0')) {
		joinThisError = 1;
		break;
	    }
	}
	if (lastArg < argc) {
	    argv[lastArg] = NULL;
	}
	stages[n].first = i;
	stages[n].count = lastArg - i;
	stages[n].joinError = joinThisError;
	n++;
    }
    return n;
}

/*
 * The null device, for {<@}null, {>@}null, {2>@}null.
 */

static TclFile
OpenNullDevice(
    Tcl_Interp *interp,
    int flags,
    int *closePtr)
{
#ifdef _WIN32
    const char *name = "NUL";
#else
    const char *name = "/dev/null";
#endif
    TclFile file = TclpOpenFile(name, flags);

    if (file == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"couldn't open the null device: %s", Tcl_PosixError(interp)));
	return NULL;
    }
    *closePtr = 1;
    return file;
}

/*
 * A redirection target of the strict syntax: a file name, always (atOK 0),
 * or a channel name for the @ forms, where "null" and "result" are reserved
 * (Tcl never names a channel so). *resultPtr is set for "result".
 */

static TclFile
StrictTarget(
    Tcl_Interp *interp,
    const char *head,
    const char *name,
    int isChannel,
    int flags,
    int *closePtr,
    int *releasePtr,
    int *resultPtr)
{
    int skip;

    *resultPtr = 0;
    if (isChannel) {
	if (strcmp(name, "null") == 0) {
	    return OpenNullDevice(interp, flags, closePtr);
	}
	if (strcmp(name, "result") == 0) {
	    *resultPtr = 1;
	    return NULL;
	}
	return FileForRedirect(interp, "@", 1, head, name, flags, &skip,
		closePtr, releasePtr);
    }
    return FileForRedirect(interp, "", 0, head, name, flags, &skip,
	    closePtr, releasePtr);
}

/*
 * The parameters of a qualified head (TIP 1 § 3.9 : {<<(enc=utf-8)}$t) :
 * {<<} and {>@}result take enc=NAME or binary (the encoding of the text,
 * or its bytes); the other heads, none. *paramsPtr : a dict (with a
 * reference) or NULL.
 */

/* dict get, the key from a C string (NULL : absent). */
Tcl_Obj *
TclPipeParam(
    Tcl_Obj *dict,
    const char *key)
{
    Tcl_Obj *k = Tcl_NewStringObj(key, -1), *v = NULL;

    Tcl_IncrRefCount(k);
    Tcl_DictObjGet(NULL, dict, k, &v);
    Tcl_DecrRefCount(k);
    return v;
}

int
TclPipeParams(
    Tcl_Interp *interp,
    Tcl_Obj *word,
    int k,
    Tcl_Obj **paramsPtr)
{
    Tcl_Obj *d, *key, *value;
    Tcl_DictSearch search;
    Tcl_Size n;
    int done, takes, hasEnc = 0, hasBinary = 0;

    *paramsPtr = NULL;
    if (TclGetAnnotationParams(interp, word, &d) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(d);
    Tcl_DictObjSize(NULL, d, &n);
    if (n == 0) {
	Tcl_DecrRefCount(d);
	return TCL_OK;
    }
    takes = (k == PH_INLIT) || (k == PH_OUTCHAN && strcmp(TclGetString(
	    TCL_WORD_CONTENT(word)), "result") == 0);
    Tcl_DictObjFirst(NULL, d, &search, &key, &value, &done);
    for (; !done; Tcl_DictObjNext(&search, &key, &value, &done)) {
	const char *ks = TclGetString(key);

	if (takes && strcmp(ks, "enc") == 0) {
	    Tcl_Encoding e = Tcl_GetEncoding(interp, TclGetString(value));

	    if (e == NULL) {
		goto fail;
	    }
	    Tcl_FreeEncoding(e);
	    hasEnc = 1;
	} else if (takes && strcmp(ks, "binary") == 0
		&& TclGetString(value)[0] == '\0') {
	    hasBinary = 1;
	} else {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "unknown parameter \"%s\" on {%s}%s", ks, TclPipeHeads[k],
		    takes ? ": must be binary or enc=encoding"
		    : ": it accepts none"));
	    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC", "PIPESYNTAX",
		    (char *)NULL);
	    goto fail;
	}
    }
    Tcl_DictObjDone(&search);
    if (hasEnc && hasBinary) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"{%s}: binary and enc exclude each other", TclPipeHeads[k]));
	Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC", "PIPESYNTAX",
		(char *)NULL);
	Tcl_DecrRefCount(d);
	return TCL_ERROR;
    }
    *paramsPtr = d;
    return TCL_OK;

  fail:
    Tcl_DictObjDone(&search);
    Tcl_DecrRefCount(d);
    return TCL_ERROR;
}

static int
RedirectedTwice(
    Tcl_Interp *interp,
    const char *what)
{
    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
	    "standard %s redirected twice", what));
    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC", "PIPESYNTAX",
	    (char *)NULL);
    return TCL_ERROR;
}

/*
 *----------------------------------------------------------------------
 *
 * StrictRedirections --
 *
 *	The strict syntax (TIP 1 § 4): only the heads of the words are
 *	syntax. {|}prog and {|&}prog begin a stage ({|&} : the stderr of the
 *	previous stage goes into the pipe too); {<}, {<<}, {<@}, {>}, {>>},
 *	{>@}, {>&}, {>>&}, {>&@}, {2>}, {2>>}, {2>@} redirect, their value
 *	being a file name, a text or a channel name ("null" and "result"
 *	reserved). Every other word is a literal argument, whatever its text.
 *	A stream is redirected once (copying to several destinations is for
 *	later). argv receives the arguments, each stage ended by NULL.
 *
 * Results:
 *	TCL_OK or TCL_ERROR (message in interp; the files already opened
 *	are in *io).
 *
 *----------------------------------------------------------------------
 */

static int
StrictRedirections(
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[],
    const char **argv,		/* Room for 2*objc+1 entries. */
    unsigned char *kinds,	/* The same : TCL_ARG_* of each argument. */
    PipeStage *stages,		/* Room for objc entries. */
    Tcl_Size *numStagesPtr,
    PipeIO *io,
    int flags)			/* As Tcl_OpenCommandChannel; without
				 * TCL_STDOUT (background), no result. */
{
    Tcl_Size i, argc = 0, n = 0;
    int inSet = 0, outSet = 0, errSet = 0, toResult, program = 0;

    /*
     * The syntax first, without opening anything: an error of syntax has no
     * side effect (no file created).
     */

    for (i = 0; i < objc; i++) {
	int k = -1;

	if (TCL_WORD_P(objv[i]) && TclGetAnnotationFromObj(interp, objv[i],
		TclPipeHeads, "redirection", TCL_ANNOT_PARAMS, &k) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (k >= 0) {
	    Tcl_Obj *params;

	    if (TclPipeParams(interp, objv[i], k, &params) != TCL_OK) {
		return TCL_ERROR;
	    }
	    if (params != NULL) {
		Tcl_DecrRefCount(params);
	    }
	}
	if (!(flags & TCL_STDOUT) && (k == PH_OUTCHAN || k == PH_OUTERRCHAN
		|| k == PH_ERRCHAN)
		&& strcmp(TclGetString(TCL_WORD_CONTENT(objv[i])),
		"result") == 0) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "{%s}result: a command in background has no result",
		    TclPipeHeads[k]));
	    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
		    "PIPESYNTAX", (char *)NULL);
	    return TCL_ERROR;
	}
	switch (k) {
	case PH_BARERR:
	    if (!program) {
		Tcl_SetObjResult(interp, Tcl_NewStringObj(
			"illegal use of {|&}: no program before it", -1));
		Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
			"PIPESYNTAX", (char *)NULL);
		return TCL_ERROR;
	    }
	    break;
	case PH_BAR:
	case -1:
	    program = 1;
	    break;
	case PH_GLOB:
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "{%}: a glob pattern, expanded by exec only", -1));
	    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
		    "PIPESYNTAX", (char *)NULL);
	    return TCL_ERROR;
	case PH_QUOTE:
	case PH_ENV:
	case PH_RAW:
	    if (!program) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"{%s}: no program before it", TclPipeHeads[k]));
		Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
			"PIPESYNTAX", (char *)NULL);
		return TCL_ERROR;
	    }
	    if (ArgumentHead(interp, k, TclGetString(TCL_WORD_CONTENT(objv[i])))
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    break;
	case PH_IN: case PH_INLIT: case PH_INCHAN:
	    if (inSet++) {
		return RedirectedTwice(interp, "input");
	    }
	    break;
	case PH_OUTERR: case PH_APPENDERR: case PH_OUTERRCHAN:
	    if (errSet++) {
		return RedirectedTwice(interp, "error");
	    }
	    /* FALLTHRU */
	case PH_OUT: case PH_APPEND: case PH_OUTCHAN:
	    if (outSet++) {
		return RedirectedTwice(interp, "output");
	    }
	    break;
	default:			/* 2> 2>> 2>@ */
	    if (errSet++) {
		return RedirectedTwice(interp, "error");
	    }
	    break;
	}
    }
    if (!program) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"no program to run in command", -1));
	Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC", "PIPESYNTAX",
		(char *)NULL);
	return TCL_ERROR;
    }

    /*
     * Then the plumbing.
     */

    for (i = 0; i < objc; i++) {
	Tcl_Obj *objPtr = objv[i];
	const char *name;
	int k = -1;

	if (TCL_WORD_P(objPtr)) {
	    (void) TclGetAnnotationFromObj(NULL, objPtr, TclPipeHeads,
		    "redirection", TCL_ANNOT_PARAMS, &k);
	    objPtr = TCL_WORD_CONTENT(objPtr);
	}
	name = TclGetString(objPtr);

	switch (k) {
	case PH_BAR:
	case PH_BARERR:
	    if (n > 0) {
		stages[n - 1].count = argc - stages[n - 1].first;
		stages[n - 1].joinError = (k == PH_BARERR);
		argv[argc++] = NULL;
	    }
	    stages[n].first = argc;
	    stages[n].joinError = 0;
	    n++;
	    kinds[argc] = TCL_ARG_DATA;
	    argv[argc++] = name;
	    break;
	case -1:			/* a literal argument */
	case PH_QUOTE:
	case PH_ENV:
	case PH_RAW:
	    if (n == 0) {
		stages[0].first = argc;
		stages[0].joinError = 0;
		n = 1;
	    }
	    kinds[argc] = (k == PH_QUOTE) ? TCL_ARG_QUOTE
		    : (k == PH_ENV) ? TCL_ARG_ENV
		    : (k == PH_RAW) ? TCL_ARG_RAW : TCL_ARG_DATA;
	    argv[argc++] = name;
	    break;
	case PH_IN:
	case PH_INLIT:
	case PH_INCHAN:
	    if (k == PH_INLIT) {
		Tcl_Obj *params;

		io->inputLiteral = name;
		(void) TclPipeParams(NULL, objv[i], k, &params);
		if (params != NULL) {
		    Tcl_Obj *v;

		    io->inputObj = objPtr;
		    Tcl_IncrRefCount(objPtr);
		    v = TclPipeParam(params, "enc");
		    if (v != NULL) {
			io->inputEncoding = Tcl_GetEncoding(NULL,
				TclGetString(v));
		    }
		    io->inputBinary = (TclPipeParam(params, "binary") != NULL);
		    Tcl_DecrRefCount(params);
		}
		break;
	    }
	    io->inputFile = StrictTarget(interp, TclPipeHeads[k], name,
		    k == PH_INCHAN, O_RDONLY, &io->inputClose,
		    &io->inputRelease, &toResult);
	    if (toResult) {
		Tcl_SetObjResult(interp, Tcl_NewStringObj(
			"{<@}result: the result is not an input", -1));
		Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
			"PIPESYNTAX", (char *)NULL);
		return TCL_ERROR;
	    }
	    if (io->inputFile == NULL) {
		return TCL_ERROR;
	    }
	    break;
	case PH_OUT:
	case PH_APPEND:
	case PH_OUTCHAN:
	case PH_OUTERR:
	case PH_APPENDERR:
	case PH_OUTERRCHAN: {
	    int both = (k >= PH_OUTERR);
	    int append = (k == PH_APPEND || k == PH_APPENDERR);
	    int isChan = (k == PH_OUTCHAN || k == PH_OUTERRCHAN);

	    io->outputFile = StrictTarget(interp, TclPipeHeads[k], name,
		    isChan, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC),
		    &io->outputClose, &io->outputRelease, &toResult);
	    if (io->outputFile == NULL && !toResult) {
		return TCL_ERROR;
	    }
	    if (both) {
		io->errorToOutput = 2;	/* resolved once the output is known */
	    }
	    break;
	}
	case PH_ERR:
	case PH_ERRAPPEND:
	case PH_ERRCHAN:
	    io->errorFile = StrictTarget(interp, TclPipeHeads[k], name,
		    k == PH_ERRCHAN, O_WRONLY | O_CREAT
		    | ((k == PH_ERRAPPEND) ? O_APPEND : O_TRUNC),
		    &io->errorClose, &io->errorRelease, &toResult);
	    if (toResult) {
		io->errorToOutput = 2;	/* {2>@}result : the old 2>@1 */
	    } else if (io->errorFile == NULL) {
		return TCL_ERROR;
	    }
	    break;
	}
    }
    stages[n - 1].count = argc - stages[n - 1].first;
    argv[argc] = NULL;
    *numStagesPtr = n;
    return TCL_OK;
}

/*
 *----------------------------------------------------------------------
 *
 * PipeRun --
 *
 *	Completes the plumbing read in *io with the defaults (the pipes asked
 *	by the caller, or the standard channels), then creates a process for
 *	each stage. The arguments of a stage are NULL-terminated in argv.
 *
 * Results:
 *	As TclCreatePipeline. The files of *io are closed or released.
 *
 *----------------------------------------------------------------------
 */

static Tcl_Size
PipeRun(
    Tcl_Interp *interp,
    const char **argv,
    const unsigned char *kinds,	/* NULL : the historical syntax. */
    const PipeStage *stages,
    Tcl_Size numStages,
    PipeIO *io,
    Tcl_Pid **pidArrayPtr,
    TclFile *inPipePtr,
    TclFile *outPipePtr,
    TclFile *errFilePtr)
{
    Tcl_Pid *pidPtr = NULL;	/* Points to malloc-ed array holding all the
				 * pids of child processes. */
    Tcl_Size numPids = 0;	/* Actual number of processes that exist at
				 * *pidPtr right now. */
    Tcl_Size i, s;
    Tcl_DString execBuffer;
    TclFile pipeIn = NULL;
    TclFile curInFile = NULL, curOutFile = NULL, curErrFile;
    Tcl_Channel channel;

    Tcl_DStringInit(&execBuffer);

    if (io->inputFile == NULL) {
	if (io->inputObj != NULL) {
	    /*
	     * {<<(enc=X)}text or {<<(binary)}bytes : the bytes are prepared
	     * here, then written as they are.
	     */

	    Tcl_DString ds;
	    Tcl_Size len;

	    Tcl_DStringInit(&ds);
	    if (io->inputBinary) {
		const unsigned char *b = Tcl_GetBytesFromObj(interp,
			io->inputObj, &len);

		if (b == NULL) {
		    goto error;
		}
		Tcl_DStringAppend(&ds, (const char *) b, len);
	    } else {
		const char *text = TclGetStringFromObj(io->inputObj, &len);

		if (Tcl_UtfToExternalDStringEx(interp, io->inputEncoding, text,
			len, TCL_ENCODING_PROFILE_STRICT, &ds, NULL)
			!= TCL_OK) {
		    Tcl_DStringFree(&ds);
		    goto error;
		}
	    }
	    io->inputFile = TclpCreateTempFileBytes(Tcl_DStringValue(&ds),
		    Tcl_DStringLength(&ds), !io->inputBinary);
	    Tcl_DStringFree(&ds);
	    if (io->inputFile == NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"couldn't create input file for command: %s",
			Tcl_PosixError(interp)));
		goto error;
	    }
	    io->inputClose = 1;
	} else if (io->inputLiteral != NULL) {
	    /*
	     * The input for the first process is immediate data coming from
	     * Tcl. Create a temporary file for it and put the data into the
	     * file.
	     */

	    io->inputFile = TclpCreateTempFile(io->inputLiteral);
	    if (io->inputFile == NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"couldn't create input file for command: %s",
			Tcl_PosixError(interp)));
		goto error;
	    }
	    io->inputClose = 1;
	} else if (inPipePtr != NULL) {
	    /*
	     * The input for the first process in the pipeline is to come from
	     * a pipe that can be written from by the caller.
	     */

	    if (TclpCreatePipe(&io->inputFile, inPipePtr) == 0) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"couldn't create input pipe for command: %s",
			Tcl_PosixError(interp)));
		goto error;
	    }
	    io->inputClose = 1;
	} else {
	    /*
	     * The input for the first process comes from stdin.
	     */

	    channel = Tcl_GetStdChannel(TCL_STDIN);
	    if (channel != NULL) {
		io->inputFile = TclpMakeFile(channel, TCL_READABLE);
		if (io->inputFile != NULL) {
		    io->inputRelease = 1;
		}
	    }
	}
    }

    if (io->outputFile == NULL) {
	if (outPipePtr != NULL) {
	    /*
	     * Output from the last process in the pipeline is to go to a pipe
	     * that can be read by the caller.
	     */

	    if (TclpCreatePipe(outPipePtr, &io->outputFile) == 0) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"couldn't create output pipe for command: %s",
			Tcl_PosixError(interp)));
		goto error;
	    }
	    io->outputClose = 1;
	} else {
	    /*
	     * The output for the last process goes to stdout.
	     */

	    channel = Tcl_GetStdChannel(TCL_STDOUT);
	    if (channel) {
		io->outputFile = TclpMakeFile(channel, TCL_WRITABLE);
		if (io->outputFile != NULL) {
		    io->outputRelease = 1;
		}
	    }
	}
    }

    if (io->errorFile == NULL) {
	if (io->errorToOutput == 2) {
	    /*
	     * Handle 2>@1 special case at end of cmd line.
	     */

	    io->errorFile = io->outputFile;
	} else if (errFilePtr != NULL) {
	    /*
	     * Set up the standard error output sink for the pipeline, if
	     * requested. Use a temporary file which is opened, then deleted.
	     * Could potentially just use pipe, but if it filled up it could
	     * cause the pipeline to deadlock: we'd be waiting for processes
	     * to complete before reading stderr, and processes couldn't
	     * complete because stderr was backed up.
	     */

	    io->errorFile = TclpCreateTempFile(NULL);
	    if (io->errorFile == NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"couldn't create error file for command: %s",
			Tcl_PosixError(interp)));
		goto error;
	    }
	    *errFilePtr = io->errorFile;
	} else {
	    /*
	     * Errors from the pipeline go to stderr.
	     */

	    channel = Tcl_GetStdChannel(TCL_STDERR);
	    if (channel) {
		io->errorFile = TclpMakeFile(channel, TCL_WRITABLE);
		if (io->errorFile != NULL) {
		    io->errorRelease = 1;
		}
	    }
	}
    }

    /*
     * Create a process for each stage.
     */

    Tcl_ReapDetachedProcs();
    pidPtr = (Tcl_Pid *)Tcl_Alloc(numStages * sizeof(Tcl_Pid));

    curInFile = io->inputFile;

    for (s = 0; s < numStages; s++) {
	int result;
	Tcl_Pid pid;
	const char *oldName;

	i = stages[s].first;

	/*
	 * Convert the program name into native form.
	 */

	if (Tcl_TranslateFileName(interp, argv[i], &execBuffer) == NULL) {
	    goto error;
	}

	/*
	 * If this is the last stage, use the specified outputFile. Otherwise
	 * create an intermediate pipe. pipeIn will become the curInFile for
	 * the next stage.
	 */

	if (s == numStages - 1) {
	    curOutFile = io->outputFile;
	} else {
	    if (TclpCreatePipe(&pipeIn, &curOutFile) == 0) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"couldn't create pipe: %s", Tcl_PosixError(interp)));
		goto error;
	    }
	}

	if (stages[s].joinError != 0) {
	    curErrFile = curOutFile;
	} else {
	    curErrFile = io->errorFile;
	}

	/*
	 * Restore argv[i], since a caller wouldn't expect the contents of
	 * argv to be modified.
	 */

	oldName = argv[i];
	argv[i] = Tcl_DStringValue(&execBuffer);
	if (kinds != NULL) {
	    result = TclpCreateProcessEx(interp, stages[s].count, argv + i,
		    kinds + i, curInFile, curOutFile, curErrFile, &pid);
	} else {
	    result = TclpCreateProcess(interp, stages[s].count, argv + i,
		    curInFile, curOutFile, curErrFile, &pid);
	}
	argv[i] = oldName;
	if (result != TCL_OK) {
	    goto error;
	}
	Tcl_DStringFree(&execBuffer);

	pidPtr[numPids] = pid;
	numPids++;
	TclProcessCreated(pid);

	/*
	 * Close off our copies of file descriptors that were set up for this
	 * child, then set up the input for the next child.
	 */

	if ((curInFile != NULL) && (curInFile != io->inputFile)) {
	    TclpCloseFile(curInFile);
	}
	curInFile = pipeIn;
	pipeIn = NULL;

	if ((curOutFile != NULL) && (curOutFile != io->outputFile)) {
	    TclpCloseFile(curOutFile);
	}
	curOutFile = NULL;
    }

    *pidArrayPtr = pidPtr;

    /*
     * All done. Cleanup open files lying around and then return.
     */

  cleanup:
    Tcl_DStringFree(&execBuffer);
    PipeIOFree(io);
    return numPids;

    /*
     * An error occurred. There could have been extra files open, such as
     * pipes between children. Clean them all up. Detach any child processes
     * that have been created.
     */

  error:
    if (pipeIn != NULL) {
	TclpCloseFile(pipeIn);
    }
    if ((curOutFile != NULL) && (curOutFile != io->outputFile)) {
	TclpCloseFile(curOutFile);
    }
    if ((curInFile != NULL) && (curInFile != io->inputFile)) {
	TclpCloseFile(curInFile);
    }
    if ((inPipePtr != NULL) && (*inPipePtr != NULL)) {
	TclpCloseFile(*inPipePtr);
	*inPipePtr = NULL;
    }
    if ((outPipePtr != NULL) && (*outPipePtr != NULL)) {
	TclpCloseFile(*outPipePtr);
	*outPipePtr = NULL;
    }
    if ((errFilePtr != NULL) && (*errFilePtr != NULL)) {
	TclpCloseFile(*errFilePtr);
	*errFilePtr = NULL;
    }
    if (pidPtr != NULL) {
	for (i = 0; i < numPids; i++) {
	    if (pidPtr[i] != (Tcl_Pid)-1) {
		Tcl_DetachPids(1, &pidPtr[i]);
	    }
	}
	Tcl_Free(pidPtr);
    }
    numPids = -1;
    goto cleanup;
}

/*
 *----------------------------------------------------------------------
 *
 * TclCreatePipeline --
 *
 *	Given an argc/argv array, instantiate a pipeline of processes as
 *	described by the argv.
 *
 *	This function is unofficially exported for use by BLT.
 *
 * Results:
 *	The return value is a count of the number of new processes created, or
 *	TCL_INDEX_NONE if an error occurred while creating the pipeline. *pidArrayPtr is
 *	filled in with the address of a dynamically allocated array giving the
 *	ids of all of the processes. It is up to the caller to free this array
 *	when it isn't needed anymore. If inPipePtr is non-NULL, *inPipePtr is
 *	filled in with the file id for the input pipe for the pipeline (if
 *	any): the caller must eventually close this file. If outPipePtr isn't
 *	NULL, then *outPipePtr is filled in with the file id for the output
 *	pipe from the pipeline: the caller must close this file. If errFilePtr
 *	isn't NULL, then *errFilePtr is filled with a file id that may be used
 *	to read error output after the pipeline completes.
 *
 * Side effects:
 *	Processes and pipes are created.
 *
 *----------------------------------------------------------------------
 */

Tcl_Size
TclCreatePipeline(
    Tcl_Interp *interp,		/* Interpreter to use for error reporting. */
    Tcl_Size argc,		/* Number of entries in argv. */
    const char **argv,		/* Array of strings describing commands in
				 * pipeline plus I/O redirection with <, <<,
				 * >, etc. Argv[argc] must be NULL. */
    Tcl_Pid **pidArrayPtr,	/* Word at *pidArrayPtr gets filled in with
				 * address of array of pids for processes in
				 * pipeline (first pid is first process in
				 * pipeline). */
    TclFile *inPipePtr,		/* If non-NULL, input to the pipeline comes
				 * from a pipe (unless overridden by
				 * redirection in the command). The file id
				 * with which to write to this pipe is stored
				 * at *inPipePtr. NULL means command specified
				 * its own input source. */
    TclFile *outPipePtr,	/* If non-NULL, output to the pipeline goes to
				 * a pipe, unless overridden by redirection in
				 * the command. The file id with which to read
				 * from this pipe is stored at *outPipePtr.
				 * NULL means command specified its own output
				 * sink. */
    TclFile *errFilePtr)	/* If non-NULL, all stderr output from the
				 * pipeline will go to a temporary file
				 * created here, and a descriptor to read the
				 * file will be left at *errFilePtr. The file
				 * will be removed already, so closing this
				 * descriptor will be the end of the file. If
				 * this is NULL, then all stderr output goes
				 * to our stderr. If the pipeline specifies
				 * redirection then the file will still be
				 * created but it will never get any data. */
{
    PipeIO io;
    PipeStage *stages;
    Tcl_Size numStages, numPids;

    if (inPipePtr != NULL) {
	*inPipePtr = NULL;
    }
    if (outPipePtr != NULL) {
	*outPipePtr = NULL;
    }
    if (errFilePtr != NULL) {
	*errFilePtr = NULL;
    }
    memset(&io, 0, sizeof(io));
    if (ClassicRedirections(interp, &argc, argv, &io) != TCL_OK) {
	PipeIOFree(&io);
	return -1;
    }
    stages = (PipeStage *)Tcl_Alloc((argc + 1) * sizeof(PipeStage));
    numStages = ClassicStages(argc, argv, stages);
    numPids = PipeRun(interp, argv, NULL, stages, numStages, &io,
	    pidArrayPtr, inPipePtr, outPipePtr, errFilePtr);
    Tcl_Free(stages);
    return numPids;
}

/*
 * The strict syntax (TIP 1 § 4): as TclCreatePipeline, from the words of
 * exec, their heads being the only syntax.
 */

static Tcl_Size
CreateStrictPipeline(
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[],
    Tcl_Pid **pidArrayPtr,
    TclFile *inPipePtr,
    TclFile *outPipePtr,
    TclFile *errFilePtr,
    int flags)
{
    PipeIO io;
    PipeStage *stages;
    const char **argv;
    unsigned char *kinds;
    Tcl_Size numStages = 0, numPids = -1;

    if (inPipePtr != NULL) {
	*inPipePtr = NULL;
    }
    if (outPipePtr != NULL) {
	*outPipePtr = NULL;
    }
    if (errFilePtr != NULL) {
	*errFilePtr = NULL;
    }
    memset(&io, 0, sizeof(io));
    argv = (const char **)Tcl_Alloc((2 * objc + 1) * sizeof(char *));
    kinds = (unsigned char *)Tcl_Alloc(2 * objc + 1);
    stages = (PipeStage *)Tcl_Alloc((objc + 1) * sizeof(PipeStage));
    if (StrictRedirections(interp, objc, objv, argv, kinds, stages,
	    &numStages, &io, flags) != TCL_OK) {
	PipeIOFree(&io);
    } else {
	numPids = PipeRun(interp, argv, kinds, stages, numStages, &io,
		pidArrayPtr, inPipePtr, outPipePtr, errFilePtr);
    }
    Tcl_Free(stages);
    Tcl_Free(kinds);
    Tcl_Free((void *)argv);
    return numPids;
}

/*
 *----------------------------------------------------------------------
 *
 * Tcl_OpenCommandChannel --
 *
 *	Opens an I/O channel to one or more subprocesses specified by argc and
 *	argv. The flags argument determines the disposition of the stdio
 *	handles. If the TCL_STDIN flag is set then the standard input for the
 *	first subprocess will be tied to the channel: writing to the channel
 *	will provide input to the subprocess. If TCL_STDIN is not set, then
 *	standard input for the first subprocess will be the same as this
 *	application's standard input. If TCL_STDOUT is set then standard
 *	output from the last subprocess can be read from the channel;
 *	otherwise it goes to this application's standard output. If TCL_STDERR
 *	is set, standard error output for all subprocesses is returned to the
 *	channel and results in an error when the channel is closed; otherwise
 *	it goes to this application's standard error. If TCL_ENFORCE_MODE is
 *	not set, then argc and argv can redirect the stdio handles to override
 *	TCL_STDIN, TCL_STDOUT, and TCL_STDERR; if it is set, then it is an
 *	error for argc and argv to override stdio channels for which
 *	TCL_STDIN, TCL_STDOUT, and TCL_STDERR have been set.
 *
 * Results:
 *	A new command channel, or NULL on failure with an error message left
 *	in interp.
 *
 * Side effects:
 *	Creates processes, opens pipes.
 *
 *----------------------------------------------------------------------
 */

static Tcl_Channel
OpenCommandChannel(
    Tcl_Interp *interp,
    Tcl_Size argc,		/* How many arguments (or words). */
    const char **argv,		/* Historical syntax; NULL : the words. */
    Tcl_Obj *const objv[],	/* Strict syntax: the words of exec. */
    int flags);

Tcl_Channel
Tcl_OpenCommandChannel(
    Tcl_Interp *interp,		/* Interpreter for error reporting. Can NOT be
				 * NULL. */
    Tcl_Size argc,		/* How many arguments. */
    const char **argv,		/* Array of arguments for command pipe. */
    int flags)			/* Or'ed combination of TCL_STDIN, TCL_STDOUT,
				 * TCL_STDERR, and TCL_ENFORCE_MODE. */
{
    return OpenCommandChannel(interp, argc, argv, NULL, flags);
}

/*
 * The strict syntax (TIP 1 § 4) : the words of exec, their heads being the
 * only syntax.
 */

Tcl_Channel
TclOpenCommandChannelObjv(
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[],
    int flags)
{
    return OpenCommandChannel(interp, objc, NULL, objv, flags);
}

static Tcl_Channel
OpenCommandChannel(
    Tcl_Interp *interp,
    Tcl_Size argc,
    const char **argv,
    Tcl_Obj *const objv[],
    int flags)
{
    TclFile *inPipePtr, *outPipePtr, *errFilePtr;
    TclFile inPipe, outPipe, errFile;
    Tcl_Size numPids;
    Tcl_Pid *pidPtr = NULL;
    Tcl_Channel channel;

    inPipe = outPipe = errFile = NULL;

    inPipePtr = (flags & TCL_STDIN) ? &inPipe : NULL;
    outPipePtr = (flags & TCL_STDOUT) ? &outPipe : NULL;
    errFilePtr = (flags & TCL_STDERR) ? &errFile : NULL;

    if (argv != NULL) {
	numPids = TclCreatePipeline(interp, argc, argv, &pidPtr, inPipePtr,
		outPipePtr, errFilePtr);
    } else {
	numPids = CreateStrictPipeline(interp, argc, objv, &pidPtr,
		inPipePtr, outPipePtr, errFilePtr, flags);
    }

    if (numPids < 0) {
	goto error;
    }

    /*
     * Verify that the pipes that were created satisfy the readable/writable
     * constraints.
     */

    if (flags & TCL_ENFORCE_MODE) {
	if ((flags & TCL_STDOUT) && (outPipe == NULL)) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "can't read output from command:"
		    " standard output was redirected", -1));
	    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
		    "BADREDIRECT", (char *)NULL);
	    goto error;
	}
	if ((flags & TCL_STDIN) && (inPipe == NULL)) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "can't write input to command:"
		    " standard input was redirected", -1));
	    Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC",
		    "BADREDIRECT", (char *)NULL);
	    goto error;
	}
    }

    channel = TclpCreateCommandChannel(outPipe, inPipe, errFile,
	    numPids, pidPtr);

    if (channel == NULL) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"pipe for command could not be created", -1));
	Tcl_SetErrorCode(interp, "TCL", "OPERATION", "EXEC", "NOPIPE", (char *)NULL);
	goto error;
    }
    return channel;

  error:
    if (pidPtr) {
	Tcl_DetachPids(numPids, pidPtr);
	Tcl_Free(pidPtr);
    }
    if (inPipe != NULL) {
	TclpCloseFile(inPipe);
    }
    if (outPipe != NULL) {
	TclpCloseFile(outPipe);
    }
    if (errFile != NULL) {
	TclpCloseFile(errFile);
    }
    return NULL;
}

/*
 * Local Variables:
 * mode: c
 * c-basic-offset: 4
 * fill-column: 78
 * End:
 */
