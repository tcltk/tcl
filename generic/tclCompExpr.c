/*
 * tclCompExpr.c --
 *
 *	This file contains the code to parse and compile Tcl expressions and
 *	implementations of the Tcl commands corresponding to expression
 *	operators, such as the command ::tcl::mathop::+ .
 *
 * Contributions from Don Porter, NIST, 2006-2007. (not subject to US copyright)
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclInt.h"
#include "tclCompile.h"		/* CompileEnv */
#include "tclParse.h"		/* CHAR_TYPE, for raw commands (TIP 759) */

/*
 * Expression parsing takes place in the routine ParseExpr(). It takes a
 * string as input, parses that string, and generates a representation of the
 * expression in the form of a tree of operators, a list of literals, a list
 * of function names, and an array of Tcl_Token's within a Tcl_Parse struct.
 * The tree is composed of OpNodes.
 */

typedef struct {
    int left;			/* "Pointer" to the left operand. */
    int right;			/* "Pointer" to the right operand. */
    union {
	int parent;		/* "Pointer" to the parent operand. */
	int prev;		/* "Pointer" joining incomplete tree stack */
    };
    unsigned char lexeme;	/* Code that identifies the operator. */
    unsigned char precedence;	/* Precedence of the operator */
    unsigned char mark;		/* Mark used to control traversal. */
    unsigned char constant;	/* Flag marking constant subexpressions. */
} OpNode;

/*
 * The storage for the tree is dynamically allocated array of OpNodes. The
 * array is grown as parsing needs dictate according to a scheme similar to
 * Tcl's string growth algorithm, so that the resizing costs are O(N) and so
 * that we use at least half the memory allocated as expressions get large.
 *
 * Each OpNode in the tree represents an operator in the expression, either
 * unary or binary. When parsing is completed successfully, a binary operator
 * OpNode will have its left and right fields filled with "pointers" to its
 * left and right operands. A unary operator OpNode will have its right field
 * filled with a pointer to its single operand. When an operand is a
 * subexpression the "pointer" takes the form of the index -- a non-negative
 * integer -- into the OpNode storage array where the root of that
 * subexpression parse tree is found.
 *
 * Non-operator elements of the expression do not get stored in the OpNode
 * tree. They are stored in the other structures according to their type.
 * Literal values get appended to the literal list. Elements that denote forms
 * of quoting or substitution known to the Tcl parser get stored as
 * Tcl_Tokens. These non-operator elements of the expression are the leaves of
 * the completed parse tree. When an operand of an OpNode is one of these leaf
 * elements, the following negative integer codes are used to indicate which
 * kind of elements it is.
 */

enum OperandTypes {
    OT_LITERAL = -3,		/* Operand is a literal in the literal list */
    OT_TOKENS = -2,		/* Operand is sequence of Tcl_Tokens */
    OT_EMPTY = -1		/* "Operand" is an empty string. This is a
				 * special case used only to represent the
				 * EMPTY lexeme. See below. */
};

/*
 * Readable macros to test whether a "pointer" value points to an operator.
 * They operate on the "non-negative integer -> operator; negative integer ->
 * a non-operator OperandType" distinction.
 */

#define IsOperator(l)	((l) >= 0)
#define NotOperator(l)	((l) < 0)

/*
 * Note that it is sufficient to store in the tree just the type of leaf
 * operand, without any explicit pointer to which leaf. This is true because
 * the traversals of the completed tree we perform are known to visit the
 * leaves in the same order as the original parse.
 *
 * In a completed parse tree, those OpNodes that are themselves (roots of
 * subexpression trees that are) operands of some operator store in their
 * parent field a "pointer" to the OpNode of that operator. The parent
 * field permits a traversal of the tree within a non-recursive routine
 * (ConvertTreeToTokens() and CompileExprTree()). This means that even
 * expression trees of great depth pose no risk of blowing the C stack.
 *
 * While the parse tree is being constructed, the same memory space is used to
 * hold the p.prev field which chains together a stack of incomplete trees
 * awaiting their right operands.
 *
 * The lexeme field is filled in with the lexeme of the operator that is
 * returned by the ParseLexeme() routine. Only lexemes for unary and binary
 * operators get stored in an OpNode. Other lexmes get different treatment.
 *
 * The precedence field provides a place to store the precedence of the
 * operator, so it need not be looked up again and again.
 *
 * The mark field is use to control the traversal of the tree, so that it can
 * be done non-recursively. The mark values are:
 */

enum Marks {
    MARK_LEFT,			/* Next step of traversal is to visit left subtree */
    MARK_RIGHT,			/* Next step of traversal is to visit right subtree */
    MARK_PARENT			/* Next step of traversal is to return to parent */
};

/*
 * The constant field is a boolean flag marking which subexpressions are
 * completely known at compile time, and are eligible for computing then
 * rather than waiting until run time.
 */

/*
 * The four category values are LEAF, UNARY, and BINARY, explained below, and
 * "uncategorized", which is used either temporarily, until context determines
 * which of the other three categories is correct, or for lexemes like
 * INVALID, which aren't really lexemes at all, but indicators of a parsing
 * error. Note that the codes must be distinct to distinguish categories, but
 * need not take the form of a bit array.
 */
enum LexemeTypes {
    /*
     * Each lexeme belongs to one of four categories, which determine its place
     * in the parse tree. We use the two high bits of the (unsigned char) value
     * to store a NODE_TYPE code.
     */
    NODE_TYPE = 0xC0,

    BINARY = 0x40,		/* This lexeme is a binary operator. An OpNode
				 * representing it should go into the parse
				 * tree, and two operands should be parsed for
				 * it in the expression. */
    UNARY = 0x80,		/* This lexeme is a unary operator. An OpNode
				 * representing it should go into the parse
				 * tree, and one operand should be parsed for
				 * it in the expression. */
    LEAF = 0xC0			/* This lexeme is a leaf operand in the parse
				 * tree. No OpNode will be placed in the tree
				 * for it. Either a literal value will be
				 * appended to the list of literals in this
				 * expression, or appropriate Tcl_Tokens will
				 * be appended in a Tcl_Parse struct to
				 * represent those leaves that require some
				 * form of substitution. */
};

enum LexemeCodes {
    /* Uncategorized lexemes */

    PLUS = 1,			/* Ambiguous. Resolves to UNARY_PLUS or
				 * BINARY_PLUS according to context. */
    MINUS = 2,			/* Ambiguous. Resolves to UNARY_MINUS or
				 * BINARY_MINUS according to context. */
    BAREWORD = 3,		/* Ambiguous. Resolves to BOOL_LIT or to
				 * FUNCTION or a parse error according to
				 * context and value. */
    INCOMPLETE = 4,		/* A parse error. Used only when the single
				 * "=" is encountered. */
    INVALID = 5,		/* A parse error. Used when any punctuation
				 * appears that's not a supported operator. */
    COMMENT = 6,		/* Comment. Lasts to end of line or end of
				 * expression, whichever comes first. */
    USER_OP = 7,		/* TIP 759: "\name", an operator defined by
				 * the command tcl::mathop::name. Resolves to
				 * UNARY_USER or BINARY_USER according to
				 * context, as "+" and "-". */

    /* Leaf lexemes */

    NUMBER = LEAF | 1,		/* For literal numbers */
    SCRIPT = LEAF | 2,		/* Script substitution; [foo] */
    BOOL_LIT = LEAF | BAREWORD,	/* For literal booleans */
    BRACED = LEAF | 4,		/* Braced string; {foo bar} */
    VARIABLE = LEAF | 5,	/* Variable substitution; $x */
    QUOTED = LEAF | 6,		/* Quoted string; "foo $bar [soom]" */
    EMPTY = LEAF | 7,		/* Used only for an empty argument list to a
				 * function. Represents the empty string
				 * within parens in the expression: rand() */
    COMMAND = LEAF | 8,		/* TIP 759: a raw command, without brackets:
				 * incr i, llength $l, foreach ... */

    /* Unary operator lexemes */

    UNARY_PLUS = UNARY | PLUS,
    UNARY_MINUS = UNARY | MINUS,
    FUNCTION = UNARY | BAREWORD,
				/* This is a bit of "creative interpretation"
				 * on the part of the parser. A function call
				 * is parsed into the parse tree according to
				 * the perspective that the function name is a
				 * unary operator and its argument list,
				 * enclosed in parens, is its operand. The
				 * additional requirements not implied
				 * generally by treatment as a unary operator
				 * -- for example, the requirement that the
				 * operand be enclosed in parens -- are hard
				 * coded in the relevant portions of
				 * ParseExpr(). We trade off the need to
				 * include such exceptional handling in the
				 * code against the need we would otherwise
				 * have for more lexeme categories. */
    START = UNARY | 4,		/* This lexeme isn't parsed from the
				 * expression text at all. It represents the
				 * start of the expression and sits at the
				 * root of the parse tree where it serves as
				 * the start/end point of traversals. */
    OPEN_PAREN = UNARY | 5,	/* Another bit of creative interpretation,
				 * where we treat "(" as a unary operator with
				 * the sub-expression between it and its
				 * matching ")" as its operand. See
				 * CLOSE_PAREN below. */
    NOT = UNARY | 6,
    BIT_NOT = UNARY | 7,
    NULL_FUNC = UNARY | 8,	/* TIP 759: made before an open paren that
				 * does not follow a function name. It does
				 * nothing, unless a comma follows at the top
				 * of the parens: it then becomes LIST. */
    LIST = UNARY | 9,		/* TIP 759: the list (a, b, ...) */
    START_LIST = UNARY | 10,	/* TIP 759: START, when a comma outside of
				 * any parens makes the whole expression a
				 * list: "(a, b), (c, d)" or "1, 2". */
    EXPAND = UNARY | 11,	/* TIP 759: {*}, expansion of an argument of
				 * a function or an element of a list. */
    UNARY_USER = UNARY | 12,	/* TIP 759: "\name x", tcl::mathop::name x */

    /* Binary operator lexemes */

    BINARY_PLUS = BINARY | PLUS,
    BINARY_MINUS = BINARY | MINUS,
    COMMA = BINARY | 3,		/* The "," operator is a low precedence binary
				 * operator that separates the arguments in a
				 * function call. The additional constraint
				 * that this operator can only legally appear
				 * at the right places within a function call
				 * argument list are hard coded within
				 * ParseExpr(). */
    MULT = BINARY | 4,
    DIVIDE = BINARY | 5,
    MOD = BINARY | 6,
    LESS = BINARY | 7,
    GREATER = BINARY | 8,
    BIT_AND = BINARY | 9,
    BIT_XOR = BINARY | 10,
    BIT_OR = BINARY | 11,
    QUESTION = BINARY | 12,	/* These two lexemes make up the */
    COLON = BINARY | 13,	/* ternary conditional operator, $x ? $y : $z.
				 * We treat them as two binary operators to
				 * avoid another lexeme category, and code the
				 * additional constraints directly in
				 * ParseExpr(). For instance, the right
				 * operand of a "?" operator must be a ":"
				 * operator. */
    LEFT_SHIFT = BINARY | 14,
    RIGHT_SHIFT = BINARY | 15,
    LEQ = BINARY | 16,
    GEQ = BINARY | 17,
    EQUAL = BINARY | 18,
    NEQ = BINARY | 19,
    AND = BINARY | 20,
    OR = BINARY | 21,
    STREQ = BINARY | 22,
    STRNEQ = BINARY | 23,
    EXPON = BINARY | 24,	/* Unlike the other binary operators, EXPON is
				 * right associative and this distinction is
				 * coded directly in ParseExpr(). */
    IN_LIST = BINARY | 25,
    NOT_IN_LIST = BINARY | 26,
    CLOSE_PAREN = BINARY | 27,	/* By categorizing the CLOSE_PAREN lexeme as a
				 * BINARY operator, the normal parsing rules
				 * for binary operators assure that a close
				 * paren will not directly follow another
				 * operator, and the machinery already in
				 * place to connect operands to operators
				 * according to precedence performs most of
				 * the work of matching open and close parens
				 * for us. In the end though, a close paren is
				 * not really a binary operator, and some
				 * special coding in ParseExpr() make sure we
				 * never put an actual CLOSE_PAREN node in the
				 * parse tree. The sub-expression between
				 * parens becomes the single argument of the
				 * matching OPEN_PAREN unary operator. */
    STR_LT = BINARY | 28,
    STR_GT = BINARY | 29,
    STR_LEQ = BINARY | 30,
    STR_GEQ = BINARY | 31,
    END = BINARY | 32,		/* This lexeme represents the end of the
				 * string being parsed. Treating it as a
				 * binary operator follows the same logic as
				 * the CLOSE_PAREN lexeme and END pairs with
				 * START, in the same way that CLOSE_PAREN
				 * pairs with OPEN_PAREN. */
    SEPARATOR = BINARY | 33,	/* TIP 282: ";", evaluates its left operand,
				 * then its right one, which is its value. */
    ASSIGN = BINARY | 34,	/* TIP 282: "=", assignment. Like EXPON, it
				 * is right associative, and this distinction
				 * is coded directly in ParseExpr(). */
    BINARY_USER = BINARY | 35	/* TIP 759: "x \name y",
				 * tcl::mathop::name x y */
};

/*
 * When ParseExpr() builds the parse tree it must choose which operands to
 * connect to which operators.  This is done according to operator precedence.
 * The greater an operator's precedence the greater claim it has to link to an
 * available operand.  The Precedence enumeration lists the precedence values
 * used by Tcl expression operators, from lowest to highest claim.  Each
 * precedence level is commented with the operators that hold that precedence.
 */

enum Precedence {
    PREC_END = 1,		/* END */
    PREC_START,			/* START */
    PREC_CLOSE_PAREN,		/* ")" */
    PREC_OPEN_PAREN,		/* "(" */
    PREC_COMMA,			/* "," */
    PREC_SEPARATOR,		/* ";" (TIP 282) */
    PREC_ASSIGN,		/* "=" (TIP 282) */
    PREC_CONDITIONAL,		/* "?", ":" */
    PREC_OR,			/* "||" */
    PREC_AND,			/* "&&" */
    PREC_BIT_OR,		/* "|" */
    PREC_BIT_XOR,		/* "^" */
    PREC_BIT_AND,		/* "&" */
    PREC_EQUAL,			/* "==", "!=", "eq", "ne", "in", "ni" */
    PREC_COMPARE,		/* "<", ">", "<=", ">=" */
    PREC_SHIFT,			/* "<<", ">>" */
    PREC_ADD,			/* "+", "-" */
    PREC_MULT,			/* "*", "/", "%" */
    PREC_EXPON,			/* "**" */
    PREC_UNARY			/* "+", "-", FUNCTION, "!", "~", NULL_FUNC,
				 * LIST */
};

/*
 * Here the same information contained in the comments above is stored in
 * inverted form, so that given a lexeme, one can quickly look up its
 * precedence value.
 */

static const unsigned char prec[] = {
    /* Non-operator lexemes */
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,
    /* Binary operator lexemes */
    PREC_ADD,			/* BINARY_PLUS */
    PREC_ADD,			/* BINARY_MINUS */
    PREC_COMMA,			/* COMMA */
    PREC_MULT,			/* MULT */
    PREC_MULT,			/* DIVIDE */
    PREC_MULT,			/* MOD */
    PREC_COMPARE,		/* LESS */
    PREC_COMPARE,		/* GREATER */
    PREC_BIT_AND,		/* BIT_AND */
    PREC_BIT_XOR,		/* BIT_XOR */
    PREC_BIT_OR,		/* BIT_OR */
    PREC_CONDITIONAL,		/* QUESTION */
    PREC_CONDITIONAL,		/* COLON */
    PREC_SHIFT,			/* LEFT_SHIFT */
    PREC_SHIFT,			/* RIGHT_SHIFT */
    PREC_COMPARE,		/* LEQ */
    PREC_COMPARE,		/* GEQ */
    PREC_EQUAL,			/* EQUAL */
    PREC_EQUAL,			/* NEQ */
    PREC_AND,			/* AND */
    PREC_OR,			/* OR */
    PREC_EQUAL,			/* STREQ */
    PREC_EQUAL,			/* STRNEQ */
    PREC_EXPON,			/* EXPON */
    PREC_EQUAL,			/* IN_LIST */
    PREC_EQUAL,			/* NOT_IN_LIST */
    PREC_CLOSE_PAREN,		/* CLOSE_PAREN */
    PREC_COMPARE,		/* STR_LT */
    PREC_COMPARE,		/* STR_GT */
    PREC_COMPARE,		/* STR_LEQ */
    PREC_COMPARE,		/* STR_GEQ */
    PREC_END,			/* END */
    PREC_SEPARATOR,		/* SEPARATOR */
    PREC_ASSIGN,		/* ASSIGN */
    PREC_MULT,			/* BINARY_USER */
    /* Expansion room for more binary operators */
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    /* Unary operator lexemes */
    PREC_UNARY,			/* UNARY_PLUS */
    PREC_UNARY,			/* UNARY_MINUS */
    PREC_UNARY,			/* FUNCTION */
    PREC_START,			/* START */
    PREC_OPEN_PAREN,		/* OPEN_PAREN */
    PREC_UNARY,			/* NOT*/
    PREC_UNARY,			/* BIT_NOT*/
    PREC_UNARY,			/* NULL_FUNC */
    PREC_UNARY,			/* LIST */
    PREC_START,			/* START_LIST */
    PREC_UNARY,			/* EXPAND */
    PREC_UNARY,			/* UNARY_USER */
};

/*
 * A table mapping lexemes to bytecode instructions, used by CompileExprTree().
 */

static const unsigned char instruction[] = {
    /* Non-operator lexemes */
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,
    /* Binary operator lexemes */
    INST_ADD,			/* BINARY_PLUS */
    INST_SUB,			/* BINARY_MINUS */
    0,				/* COMMA */
    INST_MULT,			/* MULT */
    INST_DIV,			/* DIVIDE */
    INST_MOD,			/* MOD */
    INST_LT,			/* LESS */
    INST_GT,			/* GREATER */
    INST_BITAND,		/* BIT_AND */
    INST_BITXOR,		/* BIT_XOR */
    INST_BITOR,			/* BIT_OR */
    0,				/* QUESTION */
    0,				/* COLON */
    INST_LSHIFT,		/* LEFT_SHIFT */
    INST_RSHIFT,		/* RIGHT_SHIFT */
    INST_LE,			/* LEQ */
    INST_GE,			/* GEQ */
    INST_EQ,			/* EQUAL */
    INST_NEQ,			/* NEQ */
    0,				/* AND */
    0,				/* OR */
    INST_STR_EQ,		/* STREQ */
    INST_STR_NEQ,		/* STRNEQ */
    INST_EXPON,			/* EXPON */
    INST_LIST_IN,		/* IN_LIST */
    INST_LIST_NOT_IN,		/* NOT_IN_LIST */
    0,				/* CLOSE_PAREN */
    INST_STR_LT,		/* STR_LT */
    INST_STR_GT,		/* STR_GT */
    INST_STR_LE,		/* STR_LEQ */
    INST_STR_GE,		/* STR_GEQ */
    0,				/* END */
    0,				/* SEPARATOR */
    0,				/* ASSIGN */
    0,				/* BINARY_USER */
    /* Expansion room for more binary operators */
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    /* Unary operator lexemes */
    INST_UPLUS,			/* UNARY_PLUS */
    INST_UMINUS,		/* UNARY_MINUS */
    0,				/* FUNCTION */
    0,				/* START */
    0,				/* OPEN_PAREN */
    INST_LNOT,			/* NOT*/
    INST_BITNOT,		/* BIT_NOT*/
    0,				/* NULL_FUNC */
    0,				/* LIST */
    0,				/* START_LIST */
    0,				/* EXPAND */
    0,				/* UNARY_USER */
};

/*
 * A table mapping a byte value to the corresponding lexeme for use by
 * ParseLexeme().
 */

static const unsigned char Lexeme[] = {
	INVALID		/* NUL */,	INVALID		/* SOH */,
	INVALID		/* STX */,	INVALID		/* ETX */,
	INVALID		/* EOT */,	INVALID		/* ENQ */,
	INVALID		/* ACK */,	INVALID		/* BEL */,
	INVALID		/* BS */,	INVALID		/* HT */,
	INVALID		/* LF */,	INVALID		/* VT */,
	INVALID		/* FF */,	INVALID		/* CR */,
	INVALID		/* SO */,	INVALID		/* SI */,
	INVALID		/* DLE */,	INVALID		/* DC1 */,
	INVALID		/* DC2 */,	INVALID		/* DC3 */,
	INVALID		/* DC4 */,	INVALID		/* NAK */,
	INVALID		/* SYN */,	INVALID		/* ETB */,
	INVALID		/* CAN */,	INVALID		/* EM */,
	INVALID		/* SUB */,	INVALID		/* ESC */,
	INVALID		/* FS */,	INVALID		/* GS */,
	INVALID		/* RS */,	INVALID		/* US */,
	INVALID		/* SPACE */,	0		/* ! or != */,
	QUOTED		/* " */,	0		/* # */,
	VARIABLE	/* $ */,	MOD		/* % */,
	0		/* & or && */,	INVALID		/* ' */,
	OPEN_PAREN	/* ( */,	CLOSE_PAREN	/* ) */,
	0		/* * or ** */,	PLUS		/* + */,
	COMMA		/* , */,	MINUS		/* - */,
	0		/* . */,	DIVIDE		/* / */,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0,			/* 0-9 */
	COLON		/* : */,	SEPARATOR	/* ; */,
	0		/* < or << or <= */,
	0		/* == or = */,
	0		/* > or >> or >= */,
	QUESTION	/* ? */,	INVALID		/* @ */,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,		/* A-M */
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,		/* N-Z */
	SCRIPT		/* [ */,	INVALID		/* \ */,
	INVALID		/* ] */,	BIT_XOR		/* ^ */,
	INVALID		/* _ */,	INVALID		/* ` */,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,		/* a-m */
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,		/* n-z */
	BRACED		/* { */,	0		/* | or || */,
	INVALID		/* } */,	BIT_NOT		/* ~ */,
	INVALID		/* DEL */
};

/*
 * The JumpList struct is used to create a stack of data needed for the
 * TclEmitForwardJump() and TclFixupForwardJump() calls that are performed
 * when compiling the short-circuiting operators QUESTION/COLON, AND, and OR.
 * Keeping a stack permits the CompileExprTree() routine to be non-recursive.
 */

typedef struct JumpList {
    JumpFixup jump;		/* Pass this argument to matching calls of
				 * TclEmitForwardJump() and
				 * TclFixupForwardJump(). */
    struct JumpList *next;	/* Point to next item on the stack */
} JumpList;

#define TUPLE_MAX_DEPTH 32	/* Nesting limit of (a, (b, c)) = list */

/*
 * Declarations for local functions to this file:
 */

static void		CompileExprTree(Tcl_Interp *interp, OpNode *nodes,
			    Tcl_Size index, Tcl_Obj *const **litObjvPtr,
			    Tcl_Obj *const *funcObjv, Tcl_Token *tokenPtr,
			    CompileEnv *envPtr, bool optimize);
static void		ConvertTreeToTokens(const char *start, Tcl_Size numBytes,
			    OpNode *nodes, Tcl_Token *tokenPtr,
			    Tcl_Parse *parsePtr);
static int		ExecConstantExprTree(Tcl_Interp *interp, OpNode *nodes,
			    Tcl_Size index, Tcl_Obj *const **litObjvPtr);
/*
 * TIP 759: what ParseExpr needs and gives for an expression substitution
 * [(...)].
 */

typedef struct SubstExpr {
    Tcl_Size length;		/* Bytes up to and including the "]", or 0. */
    int depth;			/* Nesting depth of [(...)] in [(...)]. */
} SubstExpr;

static int		ParseExprSubst(Tcl_Interp *interp, const char *start,
			    Tcl_Size numBytes, Tcl_Size *lengthPtr,
			    Tcl_Parse *parsePtr, int depth);
static int		AssignFollows(const char *start, Tcl_Size numBytes);
static int		ExpandPlacesValid(OpNode *nodes, unsigned int nodesUsed);
static int		HasExpandedArg(OpNode *nodes, int index);
static int		SimpleLocalName(Tcl_Obj *nameObj);
static const char *	FindTupleTarget(const char *start, Tcl_Size numBytes);
static void		CollectTuplePaths(OpNode *nodes, int index, int *path,
			    int depth, int *counter, int root, Tcl_Obj *paths,
			    CompileEnv *envPtr, Tcl_Obj *const *names,
			    int *nameIdx);
static int		TupleNamesOnly(OpNode *nodes, int index);
static int		TupleRoot(OpNode *nodes, int index);
static int		TupleLocalNames(OpNode *nodes, int index,
			    Tcl_Obj *const *names, int *countPtr);
static int		ParseExpr(Tcl_Interp *interp, const char *start,
			    Tcl_Size numBytes, OpNode **opTreePtr,
			    Tcl_Obj *litList, Tcl_Obj *funcList,
			    Tcl_Parse *parsePtr, bool parseOnly,
			    SubstExpr *substPtr);
static Tcl_Size		ParseLexeme(const char *start, Tcl_Size numBytes,
			    unsigned char *lexemePtr, Tcl_Obj **literalPtr);

/*
 *----------------------------------------------------------------------
 *
 * SeparatorPlacesValid --
 *
 *	TIP 282. Is each ";" (SEPARATOR node) outside of the arguments of a
 *	function and of the elements of a list? There, the statements it
 *	separates must be enclosed in parentheses: "max((a = 1; $a), 2)",
 *	not "max(a = 1; $a, 2)". The arguments of a function are written as
 *	the elements of a list.
 *
 *----------------------------------------------------------------------
 */

static int
SeparatorPlacesValid(
    OpNode *nodes,
    unsigned int nodesUsed)
{
    unsigned int i;

    for (i = 0; i < nodesUsed; i++) {
	int p;

	if (nodes[i].lexeme != SEPARATOR) {
	    continue;
	}
	p = nodes[i].parent;
	if (p < 0) {
	    continue;
	}
	if (nodes[p].lexeme == COMMA) {
	    return 0;		/* an element or argument among others */
	}
	if ((nodes[p].lexeme == OPEN_PAREN) && (nodes[p].parent >= 0)
		&& (nodes[nodes[p].parent].lexeme == FUNCTION)) {
	    return 0;		/* the only argument of a function */
	}
    }
    return 1;
}

/*
 *----------------------------------------------------------------------
 *
 * AssignFollows --
 *
 *	TIP 282. Is the text at START, after any white space, the
 *	assignment operator "=" (and not "==")?
 *
 *----------------------------------------------------------------------
 */

static int
AssignFollows(
    const char *start,
    Tcl_Size numBytes)
{
    Tcl_Size ws = TclParseAllWhiteSpace(start, numBytes);

    return (ws < numBytes) && (start[ws] == '=')
	    && ((ws + 1 == numBytes) || (start[ws + 1] != '='));
}

/*
 *----------------------------------------------------------------------
 *
 * SimpleLocalName --
 *
 *	TIP 282. Is the name of an assignment target simple enough (not
 *	qualified, not an array element) to be a compiled local variable?
 *
 *----------------------------------------------------------------------
 */

static int
SimpleLocalName(
    Tcl_Obj *nameObj)
{
    Tcl_Size length, i;
    const char *name = TclGetStringFromObj(nameObj, &length);

    for (i = 0; i < length; i++) {
	if (name[i] == ':' || name[i] == '(' || name[i] == ')') {
	    return 0;
	}
    }
    return length > 0;
}

/*
 *----------------------------------------------------------------------
 *
 * Tuple assignment (a, (b, c)) = $list --
 *
 *	TupleNamesOnly: is a tuple target made only of literal names, commas
 *	and parentheses? Then its literals, consumed in order while it is
 *	compiled, are exactly its leaf names.
 *
 *	TupleLocalNames: are those names all simple (not qualified, not an
 *	array element), so that each is a compiled local? *countPtr receives
 *	their number.
 *
 *	CollectTuplePaths: for each leaf name, in order, the list
 *	{LOCAL i0 i1 ...}: the compiled local of the name (or -1, the name
 *	is then taken at the same path in the list of names) and the path of
 *	indices of its value.
 *
 *----------------------------------------------------------------------
 */

static int
TupleRoot(
    OpNode *nodes,
    int index)			/* Left operand of an ASSIGN node. */
{
    /*
     * The LIST node of a tuple target, under any extra parentheses, or -1
     * when the target is not a tuple.
     */

    while (index >= 0 && (nodes[index].lexeme == NULL_FUNC
	    || nodes[index].lexeme == OPEN_PAREN)) {
	index = nodes[index].right;
    }
    return (index >= 0 && nodes[index].lexeme == LIST) ? index : -1;
}

/*
 * TuplePlacesValid: is each tuple assignment outside of the elements of a
 * list and of the arguments of a function, where it would stand among
 * others? "(a, b) = 1, 2" would assign 1 to the tuple, and leave b empty:
 * the value must be written "(a, b) = (1, 2)".
 */

static int
TuplePlacesValid(
    OpNode *nodes,
    unsigned int nodesUsed)
{
    unsigned int i;

    for (i = 0; i < nodesUsed; i++) {
	if ((nodes[i].lexeme == ASSIGN) && (TupleRoot(nodes, nodes[i].left) >= 0)
		&& (nodes[i].parent >= 0)
		&& (nodes[nodes[i].parent].lexeme == COMMA)) {
	    return 0;
	}
    }
    return 1;
}

static int
TupleNamesOnly(
    OpNode *nodes,
    int index)
{
    if (index == OT_LITERAL) {
	return 1;
    }
    if (index < 0) {
	return 0;
    }
    switch (nodes[index].lexeme) {
    case COMMA:
	return TupleNamesOnly(nodes, nodes[index].left)
		&& TupleNamesOnly(nodes, nodes[index].right);
    case OPEN_PAREN:
    case LIST:
    case NULL_FUNC:
	return TupleNamesOnly(nodes, nodes[index].right);
    default:
	return 0;
    }
}

static int
TupleLocalNames(
    OpNode *nodes,
    int index,
    Tcl_Obj *const *names,
    int *countPtr)
{
    if (index == OT_LITERAL) {
	return SimpleLocalName(names[(*countPtr)++]);
    }
    if (index < 0) {
	return 0;
    }
    switch (nodes[index].lexeme) {
    case COMMA:
	return TupleLocalNames(nodes, nodes[index].left, names, countPtr)
		&& TupleLocalNames(nodes, nodes[index].right, names, countPtr);
    case OPEN_PAREN:
    case LIST:
    case NULL_FUNC:
	return TupleLocalNames(nodes, nodes[index].right, names, countPtr);
    default:
	return 0;
    }
}

static void
CollectTuplePaths(
    OpNode *nodes,
    int index,
    int *path,
    int depth,
    int *counter,
    int root,
    Tcl_Obj *paths,
    CompileEnv *envPtr,		/* With names: compiled locals. */
    Tcl_Obj *const *names,	/* Leaf names in order, or NULL. */
    int *nameIdx)
{
    int k;

    if (index < 0 || (nodes[index].lexeme != COMMA
	    && nodes[index].lexeme != LIST && nodes[index].lexeme != OPEN_PAREN
	    && nodes[index].lexeme != NULL_FUNC)) {
	/*
	 * A leaf: a name, or any other operand whose value is a name (the
	 * list of names is then built at run time).
	 */

	Tcl_Obj *p = Tcl_NewListObj(0, NULL);
	Tcl_Size lv = -1;

	if (names != NULL) {
	    Tcl_Obj *nameObj = names[(*nameIdx)++];

	    if (envPtr->procPtr != NULL && SimpleLocalName(nameObj)) {
		Tcl_Size nlen;
		const char *nm = TclGetStringFromObj(nameObj, &nlen);

		lv = TclFindCompiledLocal(nm, nlen, 1, envPtr);
	    }
	}
	Tcl_ListObjAppendElement(NULL, p, Tcl_NewWideIntObj(lv));
	path[depth] = (*counter)++;
	for (k = 0; k <= depth; k++) {
	    Tcl_ListObjAppendElement(NULL, p, Tcl_NewWideIntObj(path[k]));
	}
	Tcl_ListObjAppendElement(NULL, paths, p);
	return;
    }
    switch (nodes[index].lexeme) {
    case COMMA:
	CollectTuplePaths(nodes, nodes[index].left, path, depth, counter, 0,
		paths, envPtr, names, nameIdx);
	CollectTuplePaths(nodes, nodes[index].right, path, depth, counter, 0,
		paths, envPtr, names, nameIdx);
	break;
    case OPEN_PAREN:
    case NULL_FUNC:
	CollectTuplePaths(nodes, nodes[index].right, path, depth, counter,
		root, paths, envPtr, names, nameIdx);
	break;
    case LIST:
	if (root) {
	    CollectTuplePaths(nodes, nodes[index].right, path, depth, counter,
		    0, paths, envPtr, names, nameIdx);
	} else if (depth + 1 < TUPLE_MAX_DEPTH) {
	    int inner = 0;

	    path[depth] = (*counter)++;
	    CollectTuplePaths(nodes, nodes[index].right, path, depth + 1,
		    &inner, 0, paths, envPtr, names, nameIdx);
	}
	break;
    default:
	break;
    }
}

/*
 *----------------------------------------------------------------------
 *
 * FindTupleTarget --
 *
 *	Tuple assignment "(a, b, c) = $list". START points at an open
 *	parenthesis. Scan forward to the matching close parenthesis and
 *	check that it is followed by a single "=" (not "=="). Strings, braces
 *	and brackets inside are skipped.
 *
 * Results:
 *	A pointer to the matching ')' when the parenthesized group is the
 *	target of an assignment, NULL otherwise.
 *
 *----------------------------------------------------------------------
 */

static const char *
FindTupleTarget(
    const char *start,
    Tcl_Size numBytes)
{
    const char *p = start, *end = start + numBytes;
    int depth = 0;

    while (p < end) {
	switch (*p) {
	case '\\':
	    p++;
	    break;
	case '"':
	    p++;
	    while (p < end && *p != '"') {
		if (*p == '\\') {
		    p++;
		}
		p++;
	    }
	    break;
	case '{': case '[': {
	    char open = *p, close = (open == '{') ? '}' : ']';
	    int d = 1;

	    p++;
	    while (p < end && d > 0) {
		if (*p == '\\') {
		    p++;
		} else if (*p == open) {
		    d++;
		} else if (*p == close) {
		    d--;
		}
		p++;
	    }
	    p--;
	    break;
	}
	case '(':
	    depth++;
	    break;
	case ')':
	    if (--depth == 0) {
		if (AssignFollows(p + 1, end - p - 1)) {
		    return p;
		}
		return NULL;
	    }
	    break;
	}
	p++;
    }
    return NULL;
}

/*
 *----------------------------------------------------------------------
 *
 * ExpandPlacesValid, HasExpandedArg --
 *
 *	TIP 759. ExpandPlacesValid: is each {*} (EXPAND node) an argument of
 *	a function or an element of a list, the only places where the
 *	elements of a value can stand for several values?
 *
 *	HasExpandedArg: has the function or list whose OPEN_PAREN node is
 *	given an expanded argument? Its arguments are the right operand of
 *	the OPEN_PAREN, separated by COMMA nodes.
 *
 *----------------------------------------------------------------------
 */

static int
ExpandPlacesValid(
    OpNode *nodes,
    unsigned int nodesUsed)
{
    unsigned int i;

    for (i = 0; i < nodesUsed; i++) {
	int p;

	if (nodes[i].lexeme != EXPAND) {
	    continue;
	}
	p = nodes[i].parent;
	while (p >= 0 && nodes[p].lexeme == COMMA) {
	    p = nodes[p].parent;
	}
	if (p >= 0 && nodes[p].lexeme == START_LIST) {
	    continue;		/* an element of the list "a, b, ..." */
	}
	if (p < 0 || nodes[p].lexeme != OPEN_PAREN) {
	    return 0;
	}
	p = nodes[p].parent;
	if (p < 0 || (nodes[p].lexeme != FUNCTION && nodes[p].lexeme != LIST)) {
	    return 0;
	}

	/*
	 * Not in the target of a (tuple) assignment.
	 */

	while (1) {
	    int q = nodes[p].parent;

	    if (q < 0 || !(nodes[q].lexeme == COMMA
		    || nodes[q].lexeme == OPEN_PAREN
		    || nodes[q].lexeme == NULL_FUNC
		    || nodes[q].lexeme == LIST)) {
		if (q >= 0 && nodes[q].lexeme == ASSIGN && nodes[q].left == p) {
		    return 0;
		}
		break;
	    }
	    p = q;
	}
    }
    return 1;
}

static int
HasExpandedArg(
    OpNode *nodes,
    int index)			/* An argument, or COMMA of arguments. */
{
    if (index < 0) {
	return 0;
    }
    switch (nodes[index].lexeme) {
    case EXPAND:
	return 1;
    case COMMA:
	return HasExpandedArg(nodes, nodes[index].left)
		|| HasExpandedArg(nodes, nodes[index].right);
    default:
	return 0;
    }
}

/*
 *----------------------------------------------------------------------
 *
 * ParseExpr --
 *
 *	Given a string, the numBytes bytes starting at start, this function
 *	parses it as a Tcl expression and constructs a tree representing the
 *	structure of the expression. The caller must pass in empty lists as
 *	the funcList and litList arguments. The elements of the parsed
 *	expression are returned to the caller as that tree, a list of literal
 *	values, a list of function names, and in Tcl_Tokens added to a
 *	Tcl_Parse struct passed in by the caller.
 *
 * Results:
 *	If the string is successfully parsed as a valid Tcl expression, TCL_OK
 *	is returned, and data about the expression structure is written to the
 *	last four arguments. If the string cannot be parsed as a valid Tcl
 *	expression, TCL_ERROR is returned, and if interp is non-NULL, an error
 *	message is written to interp.
 *
 * Side effects:
 *	Memory will be allocated. If TCL_OK is returned, the caller must clean
 *	up the returned data structures. The (OpNode *) value written to
 *	opTreePtr should be passed to Tcl_Free() and the parsePtr argument
 *	should be passed to Tcl_FreeParse(). The elements appended to the
 *	litList and funcList will automatically be freed whenever the refcount
 *	on those lists indicates they can be freed.
 *
 *----------------------------------------------------------------------
 */

static int
ParseExpr(
    Tcl_Interp *interp,		/* Used for error reporting. */
    const char *start,		/* Start of source string to parse. */
    Tcl_Size numBytes,		/* Number of bytes in string. */
    OpNode **opTreePtr,		/* Points to space where a pointer to the
				 * allocated OpNode tree should go. */
    Tcl_Obj *litList,		/* List to append literals to. */
    Tcl_Obj *funcList,		/* List to append function names to. */
    Tcl_Parse *parsePtr,	/* Structure to fill with tokens representing
				 * those operands that require run time
				 * substitutions. */
    bool parseOnly,		/* A boolean indicating whether the caller's
				 * aim is just a parse, or whether it will go
				 * on to compile the expression. Different
				 * optimizations are appropriate for the two
				 * scenarios. */
    SubstExpr *substPtr)	/* TIP 759: NULL, or the expression is the
				 * "(...)" of an expression substitution
				 * [(...)]. The parse then ends with the ")"
				 * that balances the first "(", when "]"
				 * follows it directly, and the number of
				 * bytes up to and including that "]" is
				 * written in substPtr->length (0 if there is
				 * none). */
{
    OpNode *nodes = NULL;	/* Pointer to the OpNode storage array where
				 * we build the parse tree. */
    unsigned int nodesAvailable = 64; /* Initial size of the storage array. This
				 * value establishes a minimum tree memory
				 * cost of only about 1 kilobyte, and is large
				 * enough for most expressions to parse with
				 * no need for array growth and
				 * reallocation. */
    unsigned int nodesUsed = 0;	/* Number of OpNodes filled. */
    Tcl_Size scanned = 0;	/* Capture number of byte scanned by parsing
				 * routines. */
    int lastParsed;		/* Stores info about what the lexeme parsed
				 * the previous pass through the parsing loop
				 * was. If it was an operator, lastParsed is
				 * the index of the OpNode for that operator.
				 * If it was not an operator, lastParsed holds
				 * an OperandTypes value encoding what we need
				 * to know about it. */
    int incomplete;		/* Index of the most recent incomplete tree in
				 * the OpNode array. Heads a stack of
				 * incomplete trees linked by p.prev. */
    int complete = OT_EMPTY;	/* "Index" of the complete tree (that is, a
				 * complete subexpression) determined at the
				 * moment. OT_EMPTY is a nonsense value used
				 * only to silence compiler warnings. During a
				 * parse, complete will always hold an index
				 * or an OperandTypes value pointing to an
				 * actual leaf at the time the complete tree
				 * is needed. */

    /*
     * These variables control generation of the error message.
     */

    Tcl_Obj *msg = NULL;	/* The error message. */
    Tcl_Obj *post = NULL;	/* In a few cases, an additional postscript
				 * for the error message, supplying more
				 * information after the error msg and
				 * location have been reported. */
    const char *errCode = NULL;	/* The detail word of the errorCode list, or
				 * NULL to indicate that no changes to the
				 * errorCode are to be done. */
    const char *subErrCode = NULL;
				/* Extra information for use in generating the
				 * errorCode. */
    const char *mark = "_@_";	/* In the portion of the complete error
				 * message where the error location is
				 * reported, this "mark" substring is inserted
				 * into the string being parsed to aid in
				 * pinpointing the location of the syntax
				 * error in the expression. */
    bool insertMark = false;		/* A boolean controlling whether the "mark"
				 * should be inserted. */
    const int limit = 25;	/* Portions of the error message are
				 * constructed out of substrings of the
				 * original expression. In order to keep the
				 * error message readable, we impose this
				 * limit on the substring size we extract. */
    const char *exprStart = start;
    int parenDepth = 0;		/* TIP 759: depth of parentheses, for an
				 * expression substitution [(...)]. */
    const char *tupleEnd = NULL;
				/* TIP 759: the ")" that ends the target of a
				 * tuple assignment (a, b) = list. */
    int mayAssign = (memchr(start, '=', numBytes) != NULL);

    if (substPtr != NULL) {
	substPtr->length = 0;
    }
    TclParseInit(interp, start, numBytes, parsePtr);

    nodes = (OpNode *)Tcl_AttemptAlloc(nodesAvailable * sizeof(OpNode));
    if (nodes == NULL) {
	TclNewLiteralStringObj(msg, "not enough memory to parse expression");
	errCode = "NOMEM";
	goto error;
    }

    /*
     * Initialize the parse tree with the special "START" node.
     */

    nodes->lexeme = START;
    nodes->precedence = prec[START];
    nodes->mark = MARK_RIGHT;
    nodes->constant = 1;
    incomplete = lastParsed = nodesUsed;
    nodesUsed++;

    /*
     * Main parsing loop parses one lexeme per iteration. We exit the loop
     * only when there's a syntax error with a "goto error" which takes us to
     * the error handling code following the loop, or when we've successfully
     * completed the parse and we return to the caller.
     */

    while (1) {
	OpNode *nodePtr;	/* Points to the OpNode we may fill this pass
				 * through the loop. */
	unsigned char lexeme;	/* The lexeme we parse this iteration. */
	Tcl_Obj *literal;	/* Filled by the ParseLexeme() call when a
				 * literal is parsed that has a Tcl_Obj rep
				 * worth preserving. */

	/*
	 * Each pass through this loop adds up to two more OpNodes (TIP 759: a
	 * NULL_FUNC before an open paren). Allocate space if required.
	 */

	if (nodesUsed + 1 >= nodesAvailable) {
	    size_t size = nodesUsed * 2;
	    OpNode *newPtr = NULL;

	    do {
		if (size <= UINT_MAX/sizeof(OpNode)) {
		    newPtr = (OpNode *) Tcl_AttemptRealloc(nodes,
			    size * sizeof(OpNode));
		}
	    } while ((newPtr == NULL)
		    && ((size -= (size - nodesUsed) / 2) > nodesUsed));
	    if (newPtr == NULL) {
		TclNewLiteralStringObj(msg,
			"not enough memory to parse expression");
		errCode = "NOMEM";
		goto error;
	    }
	    nodesAvailable = size;
	    nodes = newPtr;
	}
	nodePtr = nodes + nodesUsed;

	/*
	 * Skip white space between lexemes.
	 */

	scanned = TclParseAllWhiteSpace(start, numBytes);
	start += scanned;
	numBytes -= scanned;

	scanned = ParseLexeme(start, numBytes, &lexeme, &literal);

	/*
	 * Use context to categorize the lexemes that are ambiguous.
	 */

	if ((NODE_TYPE & lexeme) == 0) {
	    bool b;

	    switch (lexeme) {
	    case COMMENT:
		start += scanned;
		numBytes -= scanned;
		continue;
	    case INVALID:
		msg = Tcl_ObjPrintf("invalid character \"%.*s\"",
			(int)scanned, start);
		errCode = "BADCHAR";
		goto error;
	    case INCOMPLETE:
		msg = Tcl_ObjPrintf("incomplete operator \"%.*s\"",
			(int)scanned, start);
		errCode = "PARTOP";
		goto error;
	    case BAREWORD:

		/*
		 * Most barewords in an expression are a syntax error. The
		 * exceptions are that when a bareword is followed by an open
		 * paren, it might be a function call, and when the bareword
		 * is a legal literal boolean value, we accept that as well.
		 *
		 * TIP 282: a bareword followed by "=" is the name of the
		 * variable to assign.
		 */

		if (literal && IsOperator(lastParsed)
			&& (AssignFollows(start + scanned, numBytes - scanned)
			|| ((tupleEnd != NULL) && (start < tupleEnd)
			&& (start[scanned + TclParseAllWhiteSpace(start + scanned,
			numBytes - scanned)] != '(')))) {
		    /*
		     * In the target of a tuple assignment (TIP 759), a
		     * bareword that is not a function call is a name too.
		     */

		    Tcl_ListObjAppendElement(NULL, litList, literal);
		    complete = lastParsed = OT_LITERAL;
		    start += scanned;
		    numBytes -= scanned;
		    continue;
		}

		if (literal && start[scanned+TclParseAllWhiteSpace(
			start+scanned, numBytes-scanned)] == '(') {
		    lexeme = FUNCTION;

		    /*
		     * When we compile the expression we'll need the function
		     * name, and there's no place in the parse tree to store
		     * it, so we keep a separate list of all the function
		     * names we've parsed in the order we found them.
		     */

		    Tcl_ListObjAppendElement(NULL, funcList, literal);
		} else if (literal && Tcl_GetBooleanFromObj(NULL, literal, &b) == TCL_OK) {
		    lexeme = BOOL_LIT;
		} else {
		    /*
		     * Tricky case: see test expr-62.10
		     */

		    Tcl_Size scanned2 = scanned;
		    do {
			scanned2 += TclParseAllWhiteSpace(
				start + scanned2, numBytes - scanned2);
			scanned2 += ParseLexeme(
				start + scanned2, numBytes - scanned2, &lexeme,
				NULL);
		    } while (lexeme == COMMENT);
		    if (literal && lexeme == OPEN_PAREN) {
			/*
			 * Actually a function call, but with obscuring
			 * comments.  Skip to the start of the parentheses.
			 * Note that we assume that open parentheses are one
			 * byte long.
			 */

			lexeme = FUNCTION;
			Tcl_ListObjAppendElement(NULL, funcList, literal);
			scanned = scanned2 - 1;
			break;
		    }

		    if (literal) {
			Tcl_DecrRefCount(literal);
		    }
		    msg = Tcl_ObjPrintf("invalid bareword \"%.*s%s\"",
			    (int)((scanned < limit) ? scanned : limit - 3), start,
			    (scanned < limit) ? "" : "...");
		    post = Tcl_ObjPrintf(
			    "should be \"$%.*s%s\" or \"{%.*s%s}\"",
			    (int) ((scanned < limit) ? scanned : limit - 3),
			    start, (scanned < limit) ? "" : "...",
			    (int) ((scanned < limit) ? scanned : limit - 3),
			    start, (scanned < limit) ? "" : "...");
		    Tcl_AppendPrintfToObj(post, " or \"%.*s%s(...)\" or ...",
			    (int) ((scanned < limit) ? scanned : limit - 3),
			    start, (scanned < limit) ? "" : "...");
		    errCode = "BAREWORD";
		    if (start[0] == '0') {
			const char *stop;
			TclParseNumber(NULL, NULL, NULL, start, scanned,
				&stop, TCL_PARSE_NO_WHITESPACE);

			if (isdigit(UCHAR(*stop)) || (stop == start + 1)) {
			    switch (start[1]) {
			    case 'b':
				Tcl_AppendToObj(post,
					" (invalid binary number?)",
					TCL_AUTO_LENGTH);
				parsePtr->errorType = TCL_PARSE_BAD_NUMBER;
				errCode = "BADNUMBER";
				subErrCode = "BINARY";
				break;
			    case 'o':
				Tcl_AppendToObj(post,
					" (invalid octal number?)",
					TCL_AUTO_LENGTH);
				parsePtr->errorType = TCL_PARSE_BAD_NUMBER;
				errCode = "BADNUMBER";
				subErrCode = "OCTAL";
				break;
			    default:
				if (isdigit(UCHAR(start[1]))) {
				    Tcl_AppendToObj(post,
					    " (invalid octal number?)",
					    TCL_AUTO_LENGTH);
				    parsePtr->errorType = TCL_PARSE_BAD_NUMBER;
				    errCode = "BADNUMBER";
				    subErrCode = "OCTAL";
				}
				break;
			    }
			}
		    }
		    goto error;
		}
		break;
	    case USER_OP:
		/*
		 * TIP 759: "\name", unary after an operator (or at the
		 * start), binary after an operand, as "+" and "-". Its name
		 * is kept with the function names, in the order of parsing,
		 * which is the order in which they are compiled.
		 */

		lexeme = IsOperator(lastParsed) ? UNARY_USER : BINARY_USER;
		Tcl_ListObjAppendElement(NULL, funcList, literal);
		break;
	    case PLUS:
	    case MINUS:
		if (IsOperator(lastParsed)) {
		    /*
		     * A "+" or "-" coming just after another operator must be
		     * interpreted as a unary operator.
		     */

		    lexeme |= UNARY;
		} else {
		    lexeme |= BINARY;
		}
	    }
	}	/* Uncategorized lexemes */

	/*
	 * Handle lexeme based on its category.
	 */

	switch (NODE_TYPE & lexeme) {
	case LEAF: {
	    /*
	     * Each LEAF results in either a literal getting appended to the
	     * litList, or a sequence of Tcl_Tokens representing a Tcl word
	     * getting appended to the parsePtr->tokens. No OpNode is filled
	     * for this lexeme.
	     */

	    Tcl_Token *tokenPtr;
	    const char *end = start;
	    Tcl_Size wordIndex;
	    int code = TCL_OK;

	    /*
	     * A leaf operand appearing just after something that's not an
	     * operator is a syntax error.
	     */

	    if (NotOperator(lastParsed)) {
		msg = Tcl_ObjPrintf("missing operator at %s", mark);
		errCode = "MISSING";
		scanned = 0;
		insertMark = true;

		/*
		 * Free any literal to avoid a memleak.
		 */

		if ((lexeme == NUMBER) || (lexeme == BOOL_LIT)) {
		    Tcl_DecrRefCount(literal);
		}
		goto error;
	    }

	    switch (lexeme) {
	    case NUMBER:
	    case BOOL_LIT:
		/*
		 * TODO: Consider using a dict or hash to collapse all
		 * duplicate literals into a single representative value.
		 * (Like what is done with [split $s {}]).
		 * Pro:	~75% memory saving on expressions like
		 *	{1+1+1+1+1+.....+1} (Convert "pointer + Tcl_Obj" cost
		 *	to "pointer" cost only)
		 * Con:	Cost of the dict store/retrieve on every literal in
		 *	every expression when expressions like the above tend
		 *	to be uncommon.
		 *	The memory savings is temporary; Compiling to bytecode
		 *	will collapse things as literals are registered
		 *	anyway, so the savings applies only to the time
		 *	between parsing and compiling. Possibly important due
		 *	to high-water mark nature of memory allocation.
		 */

		Tcl_ListObjAppendElement(NULL, litList, literal);
		complete = lastParsed = OT_LITERAL;
		start += scanned;
		numBytes -= scanned;
		continue;

	    default:
		break;
	    }

	    /*
	     * Remaining LEAF cases may involve filling Tcl_Tokens, so make
	     * room for at least 2 more tokens.
	     */

	    TclGrowParseTokenArray(parsePtr, 2);
	    wordIndex = parsePtr->numTokens;
	    tokenPtr = parsePtr->tokenPtr + wordIndex;
	    tokenPtr->type = TCL_TOKEN_WORD;
	    tokenPtr->start = start;
	    parsePtr->numTokens++;

	    switch (lexeme) {
	    case QUOTED:
		code = Tcl_ParseQuotedString(NULL, start, numBytes,
			parsePtr, 1, &end);
		scanned = end - start;
		break;

	    case BRACED:
		code = Tcl_ParseBraces(NULL, start, numBytes,
			parsePtr, 1, &end);
		scanned = end - start;
		break;

	    case VARIABLE:
		code = Tcl_ParseVarName(NULL, start, numBytes, parsePtr, 1);

		/*
		 * Handle the quirk that Tcl_ParseVarName reports a successful
		 * parse even when it gets only a "$" with no variable name.
		 */

		tokenPtr = parsePtr->tokenPtr + wordIndex + 1;
		if (code == TCL_OK && tokenPtr->type != TCL_TOKEN_VARIABLE) {
		    TclNewLiteralStringObj(msg, "invalid character \"$\"");
		    errCode = "BADCHAR";
		    goto error;
		}
		scanned = tokenPtr->size;
		break;

	    case SCRIPT: {
		Tcl_Parse *nestedPtr;

		tokenPtr = parsePtr->tokenPtr + parsePtr->numTokens;
		if (numBytes > 1 && start[1] == '(') {
		    /*
		     * TIP 759: an expression substitution [(...)].
		     */

		    code = ParseExprSubst(interp, start, numBytes, &scanned,
			    parsePtr,
			    (substPtr != NULL) ? substPtr->depth + 1 : 1);
		    if (code == TCL_OK) {
			tokenPtr->type = TCL_TOKEN_SUB_EXPR;
			tokenPtr->start = start;
			tokenPtr->size = scanned;
			tokenPtr->numComponents = 0;
			parsePtr->numTokens++;
		    }
		    break;
		}

		nestedPtr = (Tcl_Parse *)
			TclStackAlloc(interp, sizeof(Tcl_Parse));
		tokenPtr->type = TCL_TOKEN_COMMAND;
		tokenPtr->start = start;
		tokenPtr->numComponents = 0;

		end = start + numBytes;
		start++;
		while (1) {
		    code = Tcl_ParseCommand(interp, start, end - start, 1,
			    nestedPtr);
		    if (code != TCL_OK) {
			parsePtr->term = nestedPtr->term;
			parsePtr->errorType = nestedPtr->errorType;
			parsePtr->incomplete = nestedPtr->incomplete;
			break;
		    }
		    start = nestedPtr->commandStart + nestedPtr->commandSize;
		    Tcl_FreeParse(nestedPtr);
		    if ((nestedPtr->term < end) && (nestedPtr->term[0] == ']')
			    && !nestedPtr->incomplete) {
			break;
		    }

		    if (start == end) {
			TclNewLiteralStringObj(msg, "missing close-bracket");
			parsePtr->term = tokenPtr->start;
			parsePtr->errorType = TCL_PARSE_MISSING_BRACKET;
			parsePtr->incomplete = 1;
			code = TCL_ERROR;
			errCode = "UNBALANCED";
			break;
		    }
		}
		TclStackFree(interp, nestedPtr);
		end = start;
		start = tokenPtr->start;
		scanned = end - start;
		tokenPtr->size = scanned;
		parsePtr->numTokens++;
		break;
	    }			/* SCRIPT case */

	    case COMMAND: {
		/*
		 * TIP 759: a raw command, a command without brackets that
		 * begins with one of the command names known to ParseLexeme.
		 * It ends at a ";", or at an operator or a close paren after
		 * a word, which are then parsed again as part of the
		 * expression, or at the end of the expression. Newlines
		 * separate the commands of a raw script.
		 */

		Tcl_Parse *nestedPtr = (Tcl_Parse *)
			TclStackAlloc(interp, sizeof(Tcl_Parse));
		const char *cmdEnd;

		tokenPtr = parsePtr->tokenPtr + parsePtr->numTokens;
		tokenPtr->type = TCL_TOKEN_CMD_IN_EXPR;
		tokenPtr->start = start;
		tokenPtr->numComponents = 0;

		end = start + numBytes;
		cmdEnd = end;
		while (1) {
		    code = Tcl_ParseCommand(interp, start, end - start,
			    TCL_CMD_NESTED_IN_EXPR, nestedPtr);
		    if (code != TCL_OK) {
			parsePtr->term = nestedPtr->term;
			parsePtr->errorType = nestedPtr->errorType;
			parsePtr->incomplete = nestedPtr->incomplete;
			break;
		    }
		    start = nestedPtr->commandStart + nestedPtr->commandSize;
		    Tcl_FreeParse(nestedPtr);
		    if ((nestedPtr->term < end) && !nestedPtr->incomplete
			    && ((nestedPtr->term[0] == ';')
			    || (nestedPtr->term[0] == '\\') || (CHAR_TYPE(
			    nestedPtr->term[0]) & (TYPE_OP | TYPE_CLOSE_PAREN)))) {
			cmdEnd = nestedPtr->term;
			break;
		    }
		    if (start >= end) {
			break;
		    }
		}
		TclStackFree(interp, nestedPtr);
		start = tokenPtr->start;
		scanned = cmdEnd - start;
		tokenPtr->size = scanned;
		parsePtr->numTokens++;
		break;
	    }			/* COMMAND case */
	    }
	    if (code != TCL_OK) {
		/*
		 * Here we handle all the syntax errors generated by the
		 * Tcl_Token generating parsing routines called in the switch
		 * just above. If the value of parsePtr->incomplete is 1, then
		 * the error was an unbalanced '[', '(', '{', or '"' and
		 * parsePtr->term is pointing to that unbalanced character. If
		 * the value of parsePtr->incomplete is 0, then the error is
		 * one of lacking whitespace following a quoted word, for
		 * example: expr {[an error {foo}bar]}, and parsePtr->term
		 * points to where the whitespace is missing. We reset our
		 * values of start and scanned so that when our error message
		 * is constructed, the location of the syntax error is sure to
		 * appear in it, even if the quoted expression is truncated.
		 */

		start = parsePtr->term;
		scanned = parsePtr->incomplete;
		if (parsePtr->incomplete) {
		    errCode = "UNBALANCED";
		}
		goto error;
	    }

	    tokenPtr = parsePtr->tokenPtr + wordIndex;
	    tokenPtr->size = scanned;
	    tokenPtr->numComponents = parsePtr->numTokens - wordIndex - 1;
	    if (!parseOnly && ((lexeme == QUOTED) || (lexeme == BRACED))) {
		/*
		 * When this expression is destined to be compiled, and a
		 * braced or quoted word within an expression is known at
		 * compile time (no runtime substitutions in it), we can store
		 * it as a literal rather than in its tokenized form. This is
		 * an advantage since the compiled bytecode is going to need
		 * the argument in Tcl_Obj form eventually, so it's just as
		 * well to get there now. Another advantage is that with this
		 * conversion, larger constant expressions might be grown and
		 * optimized.
		 *
		 * On the contrary, if the end goal of this parse is to fill a
		 * Tcl_Parse for a caller of Tcl_ParseExpr(), then it's
		 * wasteful to convert to a literal only to convert back again
		 * later.
		 */

		TclNewObj(literal);
		if (TclWordKnownAtCompileTime(tokenPtr, literal)) {
		    Tcl_ListObjAppendElement(NULL, litList, literal);
		    complete = lastParsed = OT_LITERAL;
		    parsePtr->numTokens = wordIndex;
		    break;
		}
		Tcl_DecrRefCount(literal);
	    }
	    complete = lastParsed = OT_TOKENS;
	    break;
	} /* case LEAF */

	case UNARY:
	    if (substPtr != NULL && lexeme == OPEN_PAREN) {
		parenDepth++;
	    }

	    /*
	     * A unary operator appearing just after something that's not an
	     * operator is a syntax error -- something trying to be the left
	     * operand of an operator that doesn't take one.
	     */

	    if (NotOperator(lastParsed)) {
		msg = Tcl_ObjPrintf("missing operator at %s", mark);
		scanned = 0;
		insertMark = true;
		errCode = "MISSING";
		goto error;
	    }

	    if ((lexeme == OPEN_PAREN) && (nodes[lastParsed].lexeme != FUNCTION)) {
		/*
		 * TIP 759: an open paren that is not the one of a function
		 * call. Whether it starts a list (a, b, ...) is not known
		 * yet: make room for a LIST node before it, a NULL_FUNC
		 * node, which does nothing unless a comma turns it into a
		 * LIST node.
		 */

		if (mayAssign && (tupleEnd == NULL || start > tupleEnd)) {
		    /*
		     * Is this group the target of a tuple assignment?
		     */

		    tupleEnd = FindTupleTarget(start, numBytes);
		}
		nodePtr->lexeme = NULL_FUNC;
		nodePtr->precedence = prec[NULL_FUNC];
		nodePtr->mark = MARK_RIGHT;
		nodePtr->constant = 1;
		nodePtr->prev = incomplete;
		incomplete = lastParsed = nodesUsed;
		nodesUsed++;
		nodePtr++;
	    }

	    /*
	     * Create an OpNode for the unary operator.
	     */

	    nodePtr->lexeme = lexeme;
	    nodePtr->precedence = prec[lexeme];
	    nodePtr->mark = MARK_RIGHT;

	    /*
	     * A FUNCTION cannot be a constant expression, because Tcl allows
	     * functions to return variable results with the same arguments;
	     * for example, rand(). Other unary operators can root a constant
	     * expression, so long as the argument is a constant expression.
	     */

	    nodePtr->constant = (lexeme != FUNCTION) && (lexeme != EXPAND)
		    && (lexeme != UNARY_USER);

	    /*
	     * This unary operator is a new incomplete tree, so push it onto
	     * our stack of incomplete trees. Also remember it as the last
	     * lexeme we parsed.
	     */

	    nodePtr->prev = incomplete;
	    incomplete = lastParsed = nodesUsed;
	    nodesUsed++;
	    break;

	case BINARY: {
	    OpNode *incompletePtr;
	    unsigned char precedence = prec[lexeme];

	    if (substPtr != NULL && lexeme == CLOSE_PAREN
		    && --parenDepth == 0) {
		/*
		 * TIP 759: the ")" that balances the first "(" ends an
		 * expression substitution when "]" follows it directly: ")]"
		 * is one symbol. The parse ends here: this lexeme is the last
		 * one.
		 */

		if (numBytes > 1 && start[1] == ']') {
		    substPtr->length = (start - exprStart) + 2;
		    numBytes = scanned;
		}
	    }

	    /*
	     * A binary operator appearing just after another operator is a
	     * syntax error -- one of the two operators is missing an operand.
	     */

	    if (IsOperator(lastParsed)) {
		if (((nodePtr[-1].lexeme == SEPARATOR) && ((lexeme == SEPARATOR)
			|| (lexeme == CLOSE_PAREN) || (lexeme == END)))
			|| ((nodePtr[-1].lexeme == COLON)
			&& (lexeme == SEPARATOR))) {
		    /*
		     * TIP 282: an empty statement: ";;", ";" before ")" or at
		     * the end, ":;". Its value is the empty string. Restart
		     * the parsing loop with zero characters scanned, after an
		     * empty literal.
		     */

		    TclNewLiteralStringObj(literal, "");
		    Tcl_ListObjAppendElement(NULL, litList, literal);
		    complete = lastParsed = OT_LITERAL;
		    scanned = 0;
		    if (substPtr != NULL && lexeme == CLOSE_PAREN) {
			parenDepth++;		/* The ")" is parsed again. */
		    }
		    break;
		}
		if ((lexeme == CLOSE_PAREN)
			&& (nodePtr[-1].lexeme == OPEN_PAREN)) {
		    if (nodePtr[-2].lexeme == FUNCTION) {
			/*
			 * Normally, "()" is a syntax error, but as a special
			 * case accept it as an argument list for a function.
			 * Treat this as a special LEAF lexeme, and restart
			 * the parsing loop with zero characters scanned. We
			 * will parse the ")" again the next time through, but
			 * with the OT_EMPTY leaf as the subexpression between
			 * the parens.
			 */

			scanned = 0;
			complete = lastParsed = OT_EMPTY;
			if (substPtr != NULL) {
			    parenDepth++;	/* TIP 759: ")" parsed again. */
			}
			break;
		    }
		    msg = Tcl_ObjPrintf("empty subexpression at %s", mark);
		    scanned = 0;
		    insertMark = true;
		    errCode = "EMPTY";
		    goto error;
		}

		if (nodePtr[-1].precedence > precedence) {
		    if (nodePtr[-1].lexeme == OPEN_PAREN) {
			TclNewLiteralStringObj(msg, "unbalanced open paren");
			parsePtr->errorType = TCL_PARSE_MISSING_PAREN;
			errCode = "UNBALANCED";
		    } else if (nodePtr[-1].lexeme == COMMA) {
			msg = Tcl_ObjPrintf(
				"missing function argument at %s", mark);
			scanned = 0;
			insertMark = true;
			errCode = "MISSING";
		    } else if (nodePtr[-1].lexeme == START) {
			TclNewLiteralStringObj(msg, "empty expression");
			errCode = "EMPTY";
		    }
		} else if (lexeme == CLOSE_PAREN) {
		    TclNewLiteralStringObj(msg, "unbalanced close paren");
		    errCode = "UNBALANCED";
		} else if ((lexeme == COMMA)
			&& (nodePtr[-1].lexeme == OPEN_PAREN)
			&& (nodePtr[-2].lexeme == FUNCTION)) {
		    msg = Tcl_ObjPrintf("missing function argument at %s",
			    mark);
		    scanned = 0;
		    insertMark = true;
		    errCode = "UNBALANCED";
		}
		if (msg == NULL) {
		    msg = Tcl_ObjPrintf("missing operand at %s", mark);
		    scanned = 0;
		    insertMark = true;
		    errCode = "MISSING";
		}
		goto error;
	    }

	    /*
	     * Here is where the tree comes together. At this point, we have a
	     * stack of incomplete trees corresponding to substrings that are
	     * incomplete expressions, followed by a complete tree
	     * corresponding to a substring that is itself a complete
	     * expression, followed by the binary operator we have just
	     * parsed. The incomplete trees can each be completed by adding a
	     * right operand.
	     *
	     * To illustrate with an example, when we parse the expression
	     * "1+2*3-4" and we reach this point having just parsed the "-"
	     * operator, we have these incomplete trees: START, "1+", and
	     * "2*". Next we have the complete subexpression "3". Last is the
	     * "-" we've just parsed.
	     *
	     * The next step is to join our complete tree to an operator. The
	     * choice is governed by the precedence and associativity of the
	     * competing operators. If we connect it as the right operand of
	     * our most recent incomplete tree, we get a new complete tree,
	     * and we can repeat the process. The while loop following repeats
	     * this until precedence indicates it is time to join the complete
	     * tree as the left operand of the just parsed binary operator.
	     *
	     * Continuing the example, the first pass through the loop will
	     * join "3" to "2*"; the next pass will join "2*3" to "1+". Then
	     * we'll exit the loop and join "1+2*3" to "-". When we return to
	     * parse another lexeme, our stack of incomplete trees is START
	     * and "1+2*3-".
	     */

	    while (1) {
		incompletePtr = nodes + incomplete;

		if (incompletePtr->precedence < precedence) {
		    break;
		}

		if (incompletePtr->precedence == precedence) {
		    /*
		     * Right association rules for exponentiation and
		     * assignment (TIP 282).
		     */

		    if (lexeme == EXPON || lexeme == ASSIGN) {
			break;
		    }

		    /*
		     * Special association rules for the conditional
		     * operators. The "?" and ":" operators have equal
		     * precedence, but must be linked up in sensible pairs.
		     */

		    if ((incompletePtr->lexeme == QUESTION)
			    && (NotOperator(complete)
			    || (nodes[complete].lexeme != COLON))) {
			break;
		    }
		    if ((incompletePtr->lexeme == COLON)
			    && (lexeme == QUESTION)) {
			break;
		    }
		}

		/*
		 * Some special syntax checks...
		 */

		/* Parens must balance */
		if ((incompletePtr->lexeme == OPEN_PAREN)
			&& (lexeme != CLOSE_PAREN)) {
		    TclNewLiteralStringObj(msg, "unbalanced open paren");
		    parsePtr->errorType = TCL_PARSE_MISSING_PAREN;
		    errCode = "UNBALANCED";
		    goto error;
		}

		/* Right operand of "?" must be ":" */
		if ((incompletePtr->lexeme == QUESTION)
			&& (NotOperator(complete)
			|| (nodes[complete].lexeme != COLON))) {
		    msg = Tcl_ObjPrintf("missing operator \":\" at %s", mark);
		    scanned = 0;
		    insertMark = true;
		    errCode = "MISSING";
		    goto error;
		}

		/* Operator ":" may only be right operand of "?" */
		if (IsOperator(complete)
			&& (nodes[complete].lexeme == COLON)
			&& (incompletePtr->lexeme != QUESTION)) {
		    TclNewLiteralStringObj(msg,
			    "unexpected operator \":\" "
			    "without preceding \"?\"");
		    errCode = "SURPRISE";
		    goto error;
		}

		/*
		 * Attach complete tree as right operand of most recent
		 * incomplete tree.
		 */

		incompletePtr->right = complete;
		if (IsOperator(complete)) {
		    nodes[complete].parent = incomplete;
		    incompletePtr->constant = incompletePtr->constant
			    && nodes[complete].constant;
		} else {
		    incompletePtr->constant = incompletePtr->constant
			    && (complete == OT_LITERAL);
		}

		/*
		 * The QUESTION/COLON and FUNCTION/OPEN_PAREN combinations
		 * each make up a single operator. Force them to agree whether
		 * they have a constant expression.
		 */

		if ((incompletePtr->lexeme == QUESTION)
			|| (incompletePtr->lexeme == FUNCTION)) {
		    nodes[complete].constant = incompletePtr->constant;
		}

		if ((incompletePtr->lexeme == START)
			|| (incompletePtr->lexeme == START_LIST)) {
		    /*
		     * Completing the START tree indicates we're done.
		     * Transfer the parse tree to the caller and return.
		     */

		    if (!SeparatorPlacesValid(nodes, nodesUsed)) {
			TclNewLiteralStringObj(msg, "\";\" is not allowed "
				"between the arguments of a function or the "
				"elements of a list: use parentheses");
			errCode = "SEPARATOR";
			start = parsePtr->string;
			scanned = 0;
			goto error;
		    }
		    if (!TuplePlacesValid(nodes, nodesUsed)) {
			TclNewLiteralStringObj(msg, "a tuple assignment is not "
				"allowed between the arguments of a function or "
				"the elements of a list: use parentheses, as in "
				"(a, b) = (1, 2)");
			errCode = "TUPLE";
			start = parsePtr->string;
			scanned = 0;
			goto error;
		    }
		    if (!ExpandPlacesValid(nodes, nodesUsed)) {
			TclNewLiteralStringObj(msg, "{*} is allowed only for "
				"the arguments of a function or the elements "
				"of a list");
			errCode = "EXPAND";
			start = parsePtr->string;
			scanned = 0;
			goto error;
		    }
		    *opTreePtr = nodes;
		    return TCL_OK;
		}

		/*
		 * With a right operand attached, last incomplete tree has
		 * become the complete tree. Pop it from the incomplete tree
		 * stack.
		 */

		complete = incomplete;
		incomplete = incompletePtr->prev;

		/* CLOSE_PAREN can only close one OPEN_PAREN. */
		if (incompletePtr->lexeme == OPEN_PAREN) {
		    break;
		}
	    }

	    /*
	     * More syntax checks...
	     */

	    /* Parens must balance. */
	    if (lexeme == CLOSE_PAREN) {
		if (incompletePtr->lexeme != OPEN_PAREN) {
		    TclNewLiteralStringObj(msg, "unbalanced close paren");
		    errCode = "UNBALANCED";
		    goto error;
		}
	    }

	    /*
	     * Commas must appear only in function argument lists, or in a
	     * list (a, b, ...) (TIP 759): the NULL_FUNC node made before its
	     * open paren then becomes a LIST node. A comma outside of any
	     * parens makes the whole expression a list: START becomes
	     * START_LIST.
	     */

	    if (lexeme == COMMA) {
		if ((incompletePtr->lexeme == START)
			|| (incompletePtr->lexeme == START_LIST)) {
		    incompletePtr->lexeme = START_LIST;
		} else if ((incompletePtr->lexeme == OPEN_PAREN)
			&& (incompletePtr[-1].lexeme == NULL_FUNC)) {
		    incompletePtr[-1].lexeme = LIST;
		} else if ((incompletePtr->lexeme != OPEN_PAREN)
			|| ((incompletePtr[-1].lexeme != FUNCTION)
			&& (incompletePtr[-1].lexeme != LIST))) {
		    TclNewLiteralStringObj(msg,
			    "unexpected \",\" outside function argument list");
		    errCode = "SURPRISE";
		    goto error;
		}
	    }

	    /* Operator ":" may only be right operand of "?" */
	    if (IsOperator(complete) && (nodes[complete].lexeme == COLON)) {
		TclNewLiteralStringObj(msg,
			"unexpected operator \":\" without preceding \"?\"");
		errCode = "SURPRISE";
		goto error;
	    }

	    /*
	     * Create no node for a CLOSE_PAREN lexeme.
	     */

	    if (lexeme == CLOSE_PAREN) {
		break;
	    }

	    /*
	     * Link complete tree as left operand of new node.
	     */

	    nodePtr->lexeme = lexeme;
	    nodePtr->precedence = precedence;
	    nodePtr->mark = MARK_LEFT;
	    nodePtr->left = complete;

	    /*
	     * The COMMA operator cannot be optimized, since the function
	     * needs all of its arguments, and optimization would reduce the
	     * number. Nor can the ASSIGN operator (TIP 282), whose effect is
	     * to set a variable. Other binary operators root constant
	     * expressions when both arguments are constant expressions.
	     */

	    nodePtr->constant = (lexeme != COMMA) && (lexeme != ASSIGN)
		    && (lexeme != BINARY_USER);

	    if (IsOperator(complete)) {
		nodes[complete].parent = nodesUsed;
		nodePtr->constant = nodePtr->constant
			&& nodes[complete].constant;
	    } else {
		nodePtr->constant = nodePtr->constant
			&& (complete == OT_LITERAL);
	    }

	    /*
	     * With a left operand attached and a right operand missing, the
	     * just-parsed binary operator is root of a new incomplete tree.
	     * Push it onto the stack of incomplete trees.
	     */

	    nodePtr->prev = incomplete;
	    incomplete = lastParsed = nodesUsed;
	    nodesUsed++;
	    break;
	}	/* case BINARY */
	}	/* lexeme handler */

	/* Advance past the just-parsed lexeme */
	start += scanned;
	numBytes -= scanned;
    }	/* main parsing loop */

    /*
     * We only get here if there's been an error. Any errors that didn't get a
     * suitable parsePtr->errorType, get recorded as syntax errors.
     */

  error:
    if (parsePtr->errorType == TCL_PARSE_SUCCESS) {
	parsePtr->errorType = TCL_PARSE_SYNTAX;
    }

    /*
     * Free any partial parse tree we've built.
     */

    if (nodes != NULL) {
	Tcl_Free(nodes);
    }

    if (interp == NULL) {
	/*
	 * Nowhere to report an error message, so just free it.
	 */

	if (msg) {
	    Tcl_DecrRefCount(msg);
	}
    } else {
	/*
	 * Construct the complete error message. Start with the simple error
	 * message, pulled from the interp result if necessary...
	 */

	if (msg == NULL) {
	    msg = Tcl_GetObjResult(interp);
	}

	/*
	 * Add a detailed quote from the bad expression, displaying and
	 * sometimes marking the precise location of the syntax error.
	 */

	Tcl_AppendPrintfToObj(msg, "\nin expression \"%s%.*s%.*s%s%s%.*s%s\"",
		((start - limit) < parsePtr->string) ? "" : "...",
		((start - limit) < parsePtr->string)
			? (int) (start - parsePtr->string) : (int)limit - 3,
		((start - limit) < parsePtr->string)
			? parsePtr->string : start - limit + 3,
		(scanned < limit) ? (int)scanned : (int)limit - 3, start,
		(scanned < limit) ? "" : "...", insertMark ? mark : "",
		(start + scanned + limit > parsePtr->end)
			? (int) (parsePtr->end - start) - (int)scanned : (int)limit-3,
		start + scanned,
		(start + scanned + limit > parsePtr->end) ? "" : "...");

	/*
	 * Next, append any postscript message.
	 */

	if (post != NULL) {
	    Tcl_AppendToObj(msg, ";\n", TCL_AUTO_LENGTH);
	    Tcl_AppendObjToObj(msg, post);
	    Tcl_DecrRefCount(post);
	}
	Tcl_SetObjResult(interp, msg);

	/*
	 * Finally, place context information in the errorInfo.
	 */

	numBytes = parsePtr->end - parsePtr->string;
	Tcl_AppendObjToErrorInfo(interp, Tcl_ObjPrintf(
		"\n    (parsing expression \"%.*s%s\")",
		(numBytes < limit) ? (int)numBytes : (int)limit - 3,
		parsePtr->string, (numBytes < limit) ? "" : "..."));
	if (errCode) {
	    Tcl_SetErrorCode(interp, "TCL", "PARSE", "EXPR", errCode,
		    subErrCode, (char *)NULL);
	}
    }

    return TCL_ERROR;
}

/*
 *----------------------------------------------------------------------
 *
 * ConvertTreeToTokens --
 *
 *	Given a string, the numBytes bytes starting at start, and an OpNode
 *	tree and Tcl_Token array created by passing that same string to
 *	ParseExpr(), this function writes into *parsePtr the sequence of
 *	Tcl_Tokens needed so to satisfy the historical interface provided by
 *	Tcl_ParseExpr(). Note that this routine exists only for the sake of
 *	the public Tcl_ParseExpr() routine. It is not used by Tcl itself at
 *	all.
 *
 * Results:
 *	None.
 *
 * Side effects:
 *	The Tcl_Parse *parsePtr is filled with Tcl_Tokens representing the
 *	parsed expression.
 *
 *----------------------------------------------------------------------
 */

static void
ConvertTreeToTokens(
    const char *start,
    Tcl_Size numBytes,
    OpNode *nodes,
    Tcl_Token *tokenPtr,
    Tcl_Parse *parsePtr)
{
    Tcl_Size subExprTokenIdx = 0;
    OpNode *nodePtr = nodes;
    int next = nodePtr->right;

    if (nodes->lexeme == START_LIST) {
	/*
	 * TIP 759: the whole expression is a list "a, b, ...": shown as
	 * the list (a, b, ...), a call of a function whose name, the
	 * TCL_TOKEN_OPERATOR token, is empty.
	 */

	Tcl_Token *listTokenPtr;
	Tcl_Size scanned = TclParseAllWhiteSpace(start, numBytes);

	start += scanned;
	numBytes -= scanned;
	TclGrowParseTokenArray(parsePtr, 2);
	subExprTokenIdx = parsePtr->numTokens;
	listTokenPtr = parsePtr->tokenPtr + subExprTokenIdx;
	parsePtr->numTokens += 2;
	listTokenPtr->type = TCL_TOKEN_SUB_EXPR;
	listTokenPtr->start = start;
	listTokenPtr[1].type = TCL_TOKEN_OPERATOR;
	listTokenPtr[1].start = start;
	listTokenPtr[1].size = 0;
	listTokenPtr[1].numComponents = 0;
    }

    while (1) {
	Tcl_Token *subExprTokenPtr;
	Tcl_Size scanned, parentIdx;
	unsigned char lexeme;

	/*
	 * Advance the mark so the next exit from this node won't retrace
	 * steps over ground already covered.
	 */

	nodePtr->mark++;

	/*
	 * Handle next child node or leaf.
	 */

	switch (next) {
	case OT_EMPTY:

	    /* No tokens and no characters for the OT_EMPTY leaf. */
	    break;

	case OT_LITERAL:

	    /*
	     * Skip any white space that comes before the literal.
	     */

	    scanned = TclParseAllWhiteSpace(start, numBytes);
	    start += scanned;
	    numBytes -= scanned;

	    /*
	     * Reparse the literal to get pointers into source string.
	     */

	    if ((numBytes == 0) || (*start == ';') || (*start == ')')) {
		/*
		 * TIP 282: the empty literal of an empty statement.
		 */

		scanned = 0;
	    } else {
		scanned = ParseLexeme(start, numBytes, &lexeme, NULL);
	    }

	    TclGrowParseTokenArray(parsePtr, 2);
	    subExprTokenPtr = parsePtr->tokenPtr + parsePtr->numTokens;
	    subExprTokenPtr->type = TCL_TOKEN_SUB_EXPR;
	    subExprTokenPtr->start = start;
	    subExprTokenPtr->size = scanned;
	    subExprTokenPtr->numComponents = 1;
	    subExprTokenPtr[1].type = TCL_TOKEN_TEXT;
	    subExprTokenPtr[1].start = start;
	    subExprTokenPtr[1].size = scanned;
	    subExprTokenPtr[1].numComponents = 0;

	    parsePtr->numTokens += 2;
	    start += scanned;
	    numBytes -= scanned;
	    break;

	case OT_TOKENS: {
	    /*
	     * tokenPtr points to a token sequence that came from parsing a
	     * Tcl word. A Tcl word is made up of a sequence of one or more
	     * elements. When the word is only a single element, it's been the
	     * historical practice to replace the TCL_TOKEN_WORD token
	     * directly with a TCL_TOKEN_SUB_EXPR token. However, when the
	     * word has multiple elements, a TCL_TOKEN_WORD token is kept as a
	     * grouping device so that TCL_TOKEN_SUB_EXPR always has only one
	     * element. Wise or not, these are the rules the Tcl expr parser
	     * has followed, and for the sake of those few callers of
	     * Tcl_ParseExpr() we do not change them now. Internally, we can
	     * do better.
	     */

	    Tcl_Size toCopy = tokenPtr->numComponents + 1;

	    if (tokenPtr->numComponents == tokenPtr[1].numComponents + 1) {
		/*
		 * Single element word. Copy tokens and convert the leading
		 * token to TCL_TOKEN_SUB_EXPR.
		 */

		TclGrowParseTokenArray(parsePtr, toCopy);
		subExprTokenPtr = parsePtr->tokenPtr + parsePtr->numTokens;
		memcpy(subExprTokenPtr, tokenPtr,
			toCopy * sizeof(Tcl_Token));
		subExprTokenPtr->type = TCL_TOKEN_SUB_EXPR;
		parsePtr->numTokens += toCopy;
	    } else {
		/*
		 * Multiple element word. Create a TCL_TOKEN_SUB_EXPR token to
		 * lead, with fields initialized from the leading token, then
		 * copy entire set of word tokens.
		 */

		TclGrowParseTokenArray(parsePtr, toCopy+1);
		subExprTokenPtr = parsePtr->tokenPtr + parsePtr->numTokens;
		*subExprTokenPtr = *tokenPtr;
		subExprTokenPtr->type = TCL_TOKEN_SUB_EXPR;
		subExprTokenPtr->numComponents++;
		subExprTokenPtr++;
		memcpy(subExprTokenPtr, tokenPtr,
			toCopy * sizeof(Tcl_Token));
		parsePtr->numTokens += toCopy + 1;
	    }

	    scanned = tokenPtr->start + tokenPtr->size - start;
	    start += scanned;
	    numBytes -= scanned;
	    tokenPtr += toCopy;
	    break;
	}

	default:

	    /*
	     * Advance to the child node, which is an operator.
	     */

	    nodePtr = nodes + next;

	    /*
	     * Skip any white space that comes before the subexpression.
	     */

	    scanned = TclParseAllWhiteSpace(start, numBytes);
	    start += scanned;
	    numBytes -= scanned;

	    /*
	     * Generate tokens for the operator / subexpression...
	     */

	    switch (nodePtr->lexeme) {
	    case NULL_FUNC:
	    case OPEN_PAREN:
	    case COMMA:
	    case COLON:

		/*
		 * Historical practice has been to have no Tcl_Tokens for
		 * these operators. The NULL_FUNC node made before an open
		 * paren (TIP 759) has none either.
		 */

		break;

	    default: {

		/*
		 * Remember the index of the last subexpression we were
		 * working on -- that of our parent. We'll stack it later.
		 */

		parentIdx = subExprTokenIdx;

		/*
		 * Verify space for the two leading Tcl_Tokens representing
		 * the subexpression rooted by this operator. The first
		 * Tcl_Token will be of type TCL_TOKEN_SUB_EXPR; the second of
		 * type TCL_TOKEN_OPERATOR.
		 */

		TclGrowParseTokenArray(parsePtr, 2);
		subExprTokenIdx = parsePtr->numTokens;
		subExprTokenPtr = parsePtr->tokenPtr + subExprTokenIdx;
		parsePtr->numTokens += 2;
		subExprTokenPtr->type = TCL_TOKEN_SUB_EXPR;
		subExprTokenPtr[1].type = TCL_TOKEN_OPERATOR;

		/*
		 * Our current position scanning the string is the starting
		 * point for this subexpression.
		 */

		subExprTokenPtr->start = start;

		/*
		 * Eventually, we know that the numComponents field of the
		 * Tcl_Token of type TCL_TOKEN_OPERATOR will be 0. This means
		 * we can make other use of this field for now to track the
		 * stack of subexpressions we have pending.
		 */

		subExprTokenPtr[1].numComponents = parentIdx;
		break;
	    }
	    }
	    break;
	}

	/* Determine which way to exit the node on this pass. */
    router:
	switch (nodePtr->mark) {
	case MARK_LEFT:
	    next = nodePtr->left;
	    break;

	case MARK_RIGHT:
	    next = nodePtr->right;

	    /*
	     * Skip any white space that comes before the operator.
	     */

	    scanned = TclParseAllWhiteSpace(start, numBytes);
	    start += scanned;
	    numBytes -= scanned;

	    if (nodePtr->lexeme == NULL_FUNC || nodePtr->lexeme == LIST) {
		/*
		 * TIP 759: these nodes have no text: the open paren that
		 * follows is the one of the OPEN_PAREN node. A list
		 * (a, b, ...) is shown as a call of a function whose name,
		 * the TCL_TOKEN_OPERATOR token, is empty.
		 */

		if (nodePtr->lexeme == LIST) {
		    subExprTokenPtr = parsePtr->tokenPtr + subExprTokenIdx;
		    subExprTokenPtr[1].start = start;
		    subExprTokenPtr[1].size = 0;
		}
		break;
	    }

	    /*
	     * Here we scan from the string the operator corresponding to
	     * nodePtr->lexeme.
	     */

	    scanned = ParseLexeme(start, numBytes, &lexeme, NULL);

	    switch (nodePtr->lexeme) {
	    case OPEN_PAREN:
	    case COMMA:
	    case COLON:

		/*
		 * No tokens for these lexemes -> nothing to do.
		 */

		break;

	    default:

		/*
		 * Record in the TCL_TOKEN_OPERATOR token the pointers into
		 * the string marking where the operator is.
		 */

		subExprTokenPtr = parsePtr->tokenPtr + subExprTokenIdx;
		subExprTokenPtr[1].start = start;
		subExprTokenPtr[1].size = scanned;
		break;
	    }

	    start += scanned;
	    numBytes -= scanned;
	    break;

	case MARK_PARENT:
	    switch (nodePtr->lexeme) {
	    case START_LIST:
		/* TIP 759: finish the tokens of the list. */
		subExprTokenPtr = parsePtr->tokenPtr + subExprTokenIdx;
		subExprTokenPtr->size = start - subExprTokenPtr->start;
		subExprTokenPtr->numComponents =
			(parsePtr->numTokens - subExprTokenIdx) - 1;
		return;
	    case START:

		/* When we get back to the START node, we're done. */
		return;

	    case NULL_FUNC:
	    case COMMA:
	    case COLON:

		/* No tokens for these lexemes -> nothing to do. */
		break;

	    case OPEN_PAREN:

		/*
		 * Skip past matching close paren.
		 */

		scanned = TclParseAllWhiteSpace(start, numBytes);
		start += scanned;
		numBytes -= scanned;
		scanned = ParseLexeme(start, numBytes, &lexeme, NULL);
		start += scanned;
		numBytes -= scanned;
		break;

	    default:

		/*
		 * Before we leave this node/operator/subexpression for the
		 * last time, finish up its tokens....
		 *
		 * Our current position scanning the string is where the
		 * substring for the subexpression ends.
		 */

		subExprTokenPtr = parsePtr->tokenPtr + subExprTokenIdx;
		subExprTokenPtr->size = start - subExprTokenPtr->start;

		/*
		 * All the Tcl_Tokens allocated and filled belong to
		 * this subexpression. The first token is the leading
		 * TCL_TOKEN_SUB_EXPR token, and all the rest (one fewer)
		 * are its components.
		 */

		subExprTokenPtr->numComponents =
			(parsePtr->numTokens - subExprTokenIdx) - 1;

		/*
		 * Finally, as we return up the tree to our parent, pop the
		 * parent subexpression off our subexpression stack, and
		 * fill in the zero numComponents for the operator Tcl_Token.
		 */

		parentIdx = subExprTokenPtr[1].numComponents;
		subExprTokenPtr[1].numComponents = 0;
		subExprTokenIdx = parentIdx;
		break;
	    }

	    /*
	     * Since we're returning to parent, skip child handling code.
	     */

	    nodePtr = nodes + nodePtr->parent;
	    goto router;
	}
    }
}

/*
 *----------------------------------------------------------------------
 *
 * TclParseExprSubst --
 *
 *	TIP 759. START points at "[(", the beginning of an expression
 *	substitution [(...)]. Find where it ends: the ")" that balances the
 *	first "(", directly followed by "]": ")]" is one symbol.
 *
 * Results:
 *	TCL_OK, and the length of the whole substitution, from "[" to "]",
 *	is written to *lengthPtr. TCL_ERROR if the expression is not valid
 *	or has no end: the error message is left in interp (if not NULL), and
 *	the errorType, term (the "[") and incomplete fields of parsePtr are
 *	set.
 *
 *----------------------------------------------------------------------
 */

int
TclParseExprSubst(
    Tcl_Interp *interp,		/* For error reporting, or NULL. */
    const char *start,		/* Points to "[(". */
    Tcl_Size numBytes,		/* Bytes available from start. */
    Tcl_Size *lengthPtr,	/* Receives the length of [(...)]. */
    Tcl_Parse *parsePtr)	/* Receives the error information. */
{
    return ParseExprSubst(interp, start, numBytes, lengthPtr, parsePtr, 0);
}

static int
ParseExprSubst(
    Tcl_Interp *interp,		/* For error reporting, or NULL. */
    const char *start,		/* Points to "[(". */
    Tcl_Size numBytes,		/* Bytes available from start. */
    Tcl_Size *lengthPtr,	/* Receives the length of [(...)]. */
    Tcl_Parse *parsePtr,	/* Receives the error information. */
    int depth)			/* Nesting depth in other [(...)]. */
{
    Interp *iPtr = (Interp *) interp;
    SubstExpr subst;
    OpNode *opTree = NULL;
    Tcl_Obj *litList, *funcList;
    Tcl_Size length;
    int code;
    Tcl_Parse *exprParsePtr;

    /*
     * Each nested [(...)] is parsed by a nested call of ParseExpr: limit the
     * depth, so that the C stack does not overflow. The interpreter's
     * recursion limit applies, as for nested compilations; without an
     * interpreter, the default one.
     */

    if ((depth > ((iPtr != NULL) ? iPtr->maxNestingDepth : MAX_NESTING_DEPTH))
	    || ((iPtr != NULL)
	    && (iPtr->numLevels / 5 > iPtr->maxNestingDepth / 4))) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "too many nested expression substitutions",
		    TCL_AUTO_LENGTH));
	    Tcl_SetErrorCode(interp, "TCL", "LIMIT", "STACK", (char *)NULL);
	}
	parsePtr->errorType = TCL_PARSE_SYNTAX;
	parsePtr->term = start;
	parsePtr->incomplete = 0;
	return TCL_ERROR;
    }

    exprParsePtr = (Tcl_Parse *)TclStackAlloc(interp, sizeof(Tcl_Parse));
    subst.length = 0;
    subst.depth = depth;
    TclNewObj(litList);
    TclNewObj(funcList);
    if (iPtr != NULL) {
	iPtr->numLevels++;
    }
    code = ParseExpr(interp, start + 1, numBytes - 1, &opTree, litList,
	    funcList, exprParsePtr, true /* parseOnly */, &subst);
    if (iPtr != NULL) {
	iPtr->numLevels--;
    }
    length = subst.length;
    Tcl_DecrRefCount(funcList);
    Tcl_DecrRefCount(litList);
    if (code == TCL_OK && length == 0) {
	/*
	 * A valid expression, but the string ends before the "]".
	 */

	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "missing close-bracket", TCL_AUTO_LENGTH));
	    Tcl_SetErrorCode(interp, "TCL", "PARSE", "EXPR", "UNBALANCED",
		    (char *)NULL);
	}
	exprParsePtr->errorType = TCL_PARSE_MISSING_BRACKET;
	exprParsePtr->incomplete = 1;
	code = TCL_ERROR;
    } else if (code != TCL_OK
	    && exprParsePtr->errorType == TCL_PARSE_MISSING_PAREN) {
	exprParsePtr->errorType = TCL_PARSE_MISSING_BRACKET;
	exprParsePtr->incomplete = 1;
    }
    if (code == TCL_OK) {
	*lengthPtr = 1 + length;
    } else {
	parsePtr->errorType = exprParsePtr->errorType;
	parsePtr->term = start;
	parsePtr->incomplete = exprParsePtr->incomplete;
    }
    Tcl_FreeParse(exprParsePtr);
    TclStackFree(interp, exprParsePtr);
    Tcl_Free(opTree);
    return code;
}

/*
 *----------------------------------------------------------------------
 *
 * Tcl_ParseExpr --
 *
 *	Given a string, the numBytes bytes starting at start, this function
 *	parses it as a Tcl expression and stores information about the
 *	structure of the expression in the Tcl_Parse struct indicated by the
 *	caller.
 *
 * Results:
 *	If the string is successfully parsed as a valid Tcl expression, TCL_OK
 *	is returned, and data about the expression structure is written to
 *	*parsePtr. If the string cannot be parsed as a valid Tcl expression,
 *	TCL_ERROR is returned, and if interp is non-NULL, an error message is
 *	written to interp.
 *
 * Side effects:
 *	If there is insufficient space in parsePtr to hold all the information
 *	about the expression, then additional space is malloc-ed. If the
 *	function returns TCL_OK then the caller must eventually invoke
 *	Tcl_FreeParse to release any additional space that was allocated.
 *
 *----------------------------------------------------------------------
 */

int
Tcl_ParseExpr(
    Tcl_Interp *interp,		/* Used for error reporting. */
    const char *start,		/* Start of source string to parse. */
    Tcl_Size numBytes,		/* Number of bytes in string. If -1, the
				 * string consists of all bytes up to the
				 * first null character. */
    Tcl_Parse *parsePtr)	/* Structure to fill with information about
				 * the parsed expression; any previous
				 * information in the structure is ignored. */
{
    int code;
    OpNode *opTree = NULL;	/* Will point to the tree of operators. */
    Tcl_Obj *litList;		/* List to hold the literals. */
    Tcl_Obj *funcList;		/* List to hold the functon names. */
    Tcl_Parse *exprParsePtr = (Tcl_Parse *)TclStackAlloc(interp,
	    sizeof(Tcl_Parse));	/* Holds the Tcl_Tokens of substitutions. */

    TclNewObj(litList);
    TclNewObj(funcList);
    if (numBytes < 0) {
	numBytes = (start ? strlen(start) : 0);
    }

    code = ParseExpr(interp, start, numBytes, &opTree, litList, funcList,
	    exprParsePtr, true /* parseOnly */, NULL);
    Tcl_DecrRefCount(funcList);
    Tcl_DecrRefCount(litList);

    TclParseInit(interp, start, numBytes, parsePtr);
    if (code == TCL_OK) {
	ConvertTreeToTokens(start, numBytes,
		opTree, exprParsePtr->tokenPtr, parsePtr);
    } else {
	parsePtr->term = exprParsePtr->term;
	parsePtr->errorType = exprParsePtr->errorType;
    }

    Tcl_FreeParse(exprParsePtr);
    TclStackFree(interp, exprParsePtr);
    Tcl_Free(opTree);
    return code;
}

/*
 *----------------------------------------------------------------------
 *
 * ParseLexeme --
 *
 *	Parse a single lexeme from the start of a string, scanning no more
 *	than numBytes bytes.
 *
 * Results:
 *	Returns the number of bytes scanned to produce the lexeme.
 *
 * Side effects:
 *	Code identifying lexeme parsed is written to *lexemePtr.
 *
 *----------------------------------------------------------------------
 */

static Tcl_Size
ParseLexeme(
    const char *start,		/* Start of lexeme to parse. */
    Tcl_Size numBytes,		/* Number of bytes in string. */
    unsigned char *lexemePtr,	/* Write code of parsed lexeme to this
				 * storage. */
    Tcl_Obj **literalPtr)	/* Write corresponding literal value to this
				 * storage, if non-NULL. */
{
    const char *end;
    int ch;
    Tcl_Obj *literal = NULL;
    unsigned char byte;

    if (numBytes == 0) {
	*lexemePtr = END;
	return 0;
    }

    /*
     * TIP 759: "\name", a user-defined operator: a backslash directly
     * followed by a letter, then letters, digits and underscores. A bare
     * backslash was an error in an expression (backslash-newline is white
     * space, skipped before).
     */

    if ((start[0] == '\\') && (numBytes > 1) && isalpha(UCHAR(start[1]))) {
	end = start + 2;
	while ((end < start + numBytes)
		&& (isalnum(UCHAR(*end)) || (*end == '_'))) {
	    end++;
	}
	*lexemePtr = USER_OP;
	if (literalPtr) {
	    *literalPtr = Tcl_NewStringObj(start + 1, end - start - 1);
	}
	return end - start;
    }

    /*
     * TIP 759: a raw command, one of these command names followed by a
     * space.
     */

    if (islower(UCHAR(*start))) {
	static const char *const rawCommands[] = {
	    "concat", "dict", "for", "foreach", "global", "if", "incr",
	    "lappend", "lassign", "lindex", "llength", "lmap", "lrange",
	    "lset", "namespace", "return", "string", "switch", "upvar",
	    "variable", "while", NULL
	};
	const char *const *namePtr;

	for (namePtr = rawCommands; *namePtr != NULL; namePtr++) {
	    size_t length = strlen(*namePtr);

	    if (((*namePtr)[0] == *start) && ((size_t) numBytes > length)
		    && (start[length] == ' ')
		    && (memcmp(start, *namePtr, length) == 0)) {
		*lexemePtr = COMMAND;
		return 0;
	    }
	}
    }
    if ((numBytes > 3) && (start[0] == '{') && (start[1] == '*')
	    && (start[2] == '}')) {
	/*
	 * TIP 759: "{*}" directly followed by the beginning of an operand is
	 * the expansion of an argument (a syntax error before). Otherwise, as
	 * before, it is the braced word "*": {*} eq "*", {*}eq "*", {*}-1.
	 */

	unsigned char next;

	ParseLexeme(start + 3, numBytes - 3, &next, NULL);
	if (((next & NODE_TYPE) == LEAF) || (next == BAREWORD)
		|| (next == OPEN_PAREN)) {
	    *lexemePtr = EXPAND;
	    return 3;
	}
    }
    byte = UCHAR(*start);
    if (byte < sizeof(Lexeme) && Lexeme[byte] != 0) {
	*lexemePtr = Lexeme[byte];
	return 1;
    }
    switch (byte) {
    case '#': {
	/*
	 * Scan forward over the comment contents.
	 */
	Tcl_Size size;

	for (size = 0; byte != '\n' && byte != 0 && size < numBytes; size++) {
	    byte = UCHAR(start[size]);
	}
	*lexemePtr = COMMENT;
	return size - (byte == '\n');
    }

    case '*':
	if ((numBytes > 1) && (start[1] == '*')) {
	    *lexemePtr = EXPON;
	    return 2;
	}
	*lexemePtr = MULT;
	return 1;

    case '=':
	if ((numBytes > 1) && (start[1] == '=')) {
	    *lexemePtr = EQUAL;
	    return 2;
	}
	*lexemePtr = ASSIGN;		/* TIP 282 */
	return 1;

    case '!':
	if ((numBytes > 1) && (start[1] == '=')) {
	    *lexemePtr = NEQ;
	    return 2;
	}
	*lexemePtr = NOT;
	return 1;

    case '&':
	if ((numBytes > 1) && (start[1] == '&')) {
	    *lexemePtr = AND;
	    return 2;
	}
	*lexemePtr = BIT_AND;
	return 1;

    case '|':
	if ((numBytes > 1) && (start[1] == '|')) {
	    *lexemePtr = OR;
	    return 2;
	}
	*lexemePtr = BIT_OR;
	return 1;

    case '<':
	if (numBytes > 1) {
	    switch (start[1]) {
	    case '<':
		*lexemePtr = LEFT_SHIFT;
		return 2;
	    case '=':
		*lexemePtr = LEQ;
		return 2;
	    }
	}
	*lexemePtr = LESS;
	return 1;

    case '>':
	if (numBytes > 1) {
	    switch (start[1]) {
	    case '>':
		*lexemePtr = RIGHT_SHIFT;
		return 2;
	    case '=':
		*lexemePtr = GEQ;
		return 2;
	    }
	}
	*lexemePtr = GREATER;
	return 1;

    case 'i':
	if ((numBytes > 1) && (start[1] == 'n')
		&& ((numBytes == 2) || start[2] & 0x80 || !isalpha(UCHAR(start[2])))) {
	    /*
	     * Must make this check so we can tell the difference between the
	     * "in" operator and the "int" function name and the "infinity"
	     * numeric value.
	     */

	    *lexemePtr = IN_LIST;
	    return 2;
	}
	break;

    case 'e':
	if ((numBytes > 1) && (start[1] == 'q')
		&& ((numBytes == 2) || start[2] & 0x80 || !isalpha(UCHAR(start[2])))) {
	    *lexemePtr = STREQ;
	    return 2;
	}
	break;

    case 'n':
	if ((numBytes > 1)
		&& ((numBytes == 2) || start[2] & 0x80 || !isalpha(UCHAR(start[2])))) {
	    switch (start[1]) {
	    case 'e':
		*lexemePtr = STRNEQ;
		return 2;
	    case 'i':
		*lexemePtr = NOT_IN_LIST;
		return 2;
	    }
	}
	break;

    case 'l':
	if ((numBytes > 1)
		&& ((numBytes == 2) || start[2] & 0x80 || !isalpha(UCHAR(start[2])))) {
	    switch (start[1]) {
	    case 't':
		*lexemePtr = STR_LT;
		return 2;
	    case 'e':
		*lexemePtr = STR_LEQ;
		return 2;
	    }
	}
	break;

    case 'g':
	if ((numBytes > 1)
		&& ((numBytes == 2) || start[2] & 0x80 || !isalpha(UCHAR(start[2])))) {
	    switch (start[1]) {
	    case 't':
		*lexemePtr = STR_GT;
		return 2;
	    case 'e':
		*lexemePtr = STR_GEQ;
		return 2;
	    }
	}
	break;
    }

    TclNewObj(literal);
    if (TclParseNumber(NULL, literal, NULL, start, numBytes, &end,
	    TCL_PARSE_NO_WHITESPACE) == TCL_OK) {
	if (end < start + numBytes && !TclIsBareword(*end)) {
	number:
	    *lexemePtr = NUMBER;
	    if (literalPtr) {
		if(!TclAttemptInitStringRep(literal, start, end-start)) {
		    Tcl_DecrRefCount(literal);
		    literal = NULL;
		}
		*literalPtr = literal;
	    } else {
		Tcl_DecrRefCount(literal);
	    }
	    return (end-start);
	} else {
	    unsigned char lexeme;

	    /*
	     * We have a number followed directly by bareword characters
	     * (alpha, digit, underscore).  Is this a number followed by
	     * bareword syntax error?  Or should we join into one bareword?
	     * Example: Inf + luence + () becomes a valid function call.
	     * [Bug 3401704]
	     */
	    if (TclHasInternalRep(literal, &tclDoubleType)) {
		const char *p = start;

		while (p < end) {
		    if (!TclIsBareword(*p++)) {
			/*
			 * The number has non-bareword characters, so we
			 * must treat it as a number.
			 */
			goto number;
		    }
		}
	    }
	    ParseLexeme(end, numBytes-(end-start), &lexeme, NULL);
	    if ((NODE_TYPE & lexeme) == BINARY) {
		/*
		 * The bareword characters following the number take the
		 * form of an operator (eq, ne, in, ni, ...) so we treat
		 * as number + operator.
		 */
		goto number;
	    }

	    /*
	     * Otherwise, fall through and parse the whole as a bareword.
	     */
	}
    }

    /*
     * We reject leading underscores in bareword.  No sensible reason why.
     * Might be inspired by reserved identifier rules in C, which of course
     * have no direct relevance here.
     */

    if (!TclIsBareword(*start) || *start == '_') {
	Tcl_Size scanned;
	if (Tcl_UtfCharComplete(start, numBytes)) {
	    scanned = TclUtfToUniChar(start, &ch);
	} else {
	    char utfBytes[8];

	    memcpy(utfBytes, start, numBytes);
	    utfBytes[numBytes] = '\0';
	    scanned = TclUtfToUniChar(utfBytes, &ch);
	}
	*lexemePtr = INVALID;
	Tcl_DecrRefCount(literal);
	return scanned;
    }
    end = start;
    while (numBytes && TclIsBareword(*end)) {
	end += 1;
	numBytes -= 1;
    }
    *lexemePtr = BAREWORD;
    if (literalPtr) {
	Tcl_SetStringObj(literal, start, end-start);
	*literalPtr = literal;
    } else {
	Tcl_DecrRefCount(literal);
    }
    return (end-start);
}

/*
 *----------------------------------------------------------------------
 *
 * TclCompileExpr --
 *
 *	This procedure compiles a string containing a Tcl expression into Tcl
 *	bytecodes.
 *
 * Results:
 *	None.
 *
 * Side effects:
 *	Adds instructions to envPtr to evaluate the expression at runtime.
 *
 *----------------------------------------------------------------------
 */

void
TclCompileExpr(
    Tcl_Interp *interp,		/* Used for error reporting. */
    const char *script,		/* The source script to compile. */
    Tcl_Size numBytes,		/* Number of bytes in script. */
    CompileEnv *envPtr,		/* Holds resulting instructions. */
    bool optimize)		/* false for one-off expressions. */
{
    OpNode *opTree = NULL;	/* Will point to the tree of operators */
    Tcl_Obj *litList;		/* List to hold the literals */
    Tcl_Obj *funcList;		/* List to hold the functon names*/
    Tcl_Parse *parsePtr = (Tcl_Parse *)TclStackAlloc(interp, sizeof(Tcl_Parse));
				/* Holds the Tcl_Tokens of substitutions */
    int code;

    TclNewObj(litList);
    TclNewObj(funcList);
    code = ParseExpr(interp, script, numBytes, &opTree, litList,
	    funcList, parsePtr, false /* parseOnly */, NULL);

    if (code == TCL_OK) {
	/*
	 * Valid parse; compile the tree.
	 */

	Tcl_Size objc;
	Tcl_Obj *const *litObjv;
	Tcl_Obj **funcObjv;

	/* TIP #280 : Track Lines within the expression */
	TclAdvanceLines(&envPtr->line, script,
		script + TclParseAllWhiteSpace(script, numBytes));

	TclListObjGetElements(NULL, litList, &objc, (Tcl_Obj ***)&litObjv);
	TclListObjGetElements(NULL, funcList, &objc, &funcObjv);
	CompileExprTree(interp, opTree, 0, &litObjv, funcObjv,
		parsePtr->tokenPtr, envPtr, optimize);
    } else {
	TclCompileSyntaxError(interp, envPtr);
    }

    Tcl_FreeParse(parsePtr);
    TclStackFree(interp, parsePtr);
    Tcl_DecrRefCount(funcList);
    Tcl_DecrRefCount(litList);
    Tcl_Free(opTree);
}

/*
 *----------------------------------------------------------------------
 *
 * ExecConstantExprTree --
 *
 *	Compiles and executes bytecode for the subexpression tree at index
 *	in the nodes array.  This subexpression must be constant, made up
 *	of only constant operators (not functions) and literals.
 *
 * Results:
 *	A standard Tcl return code and result left in interp.
 *
 * Side effects:
 *	Consumes subtree of nodes rooted at index.  Advances the pointer
 *	*litObjvPtr.
 *
 *----------------------------------------------------------------------
 */

static int
ExecConstantExprTree(
    Tcl_Interp *interp,
    OpNode *nodes,
    Tcl_Size index,
    Tcl_Obj *const **litObjvPtr)
{
    CompileEnv *envPtr;
    ByteCode *byteCodePtr;
    int code;
    NRE_callback *rootPtr = TOP_CB(interp);

    /*
     * Note we are compiling an expression with literal arguments. This means
     * there can be no [info frame] calls when we execute the resulting
     * bytecode, so there's no need to tend to TIP 280 issues.
     */

    envPtr = (CompileEnv *)TclStackAlloc(interp, sizeof(CompileEnv));
    TclInitCompileEnv(interp, envPtr, NULL, 0, NULL, 0);
    CompileExprTree(interp, nodes, index, litObjvPtr, NULL, NULL, envPtr,
	    false /* optimize */);
    OP(				DONE);
    byteCodePtr = TclInitByteCode(envPtr);
    TclFreeCompileEnv(envPtr);
    TclStackFree(interp, envPtr);
    TclNRExecuteByteCode(interp, byteCodePtr);
    code = TclNRRunCallbacks(interp, TCL_OK, rootPtr);
    TclReleaseByteCode(byteCodePtr);
    return code;
}

/*
 *----------------------------------------------------------------------
 *
 * CompileExprTree --
 *
 *	Compiles and writes to envPtr instructions for the subexpression tree
 *	at index in the nodes array. (*litObjvPtr) must point to the proper
 *	location in a corresponding literals list. Likewise, when non-NULL,
 *	funcObjv and tokenPtr must point into matching arrays of function
 *	names and Tcl_Token's derived from earlier call to ParseExpr(). When
 *	optimize is true, any constant subexpressions will be precomputed.
 *
 * Results:
 *	None.
 *
 * Side effects:
 *	Adds instructions to envPtr to evaluate the expression at runtime.
 *	Consumes subtree of nodes rooted at index. Advances the pointer
 *	*litObjvPtr.
 *
 *----------------------------------------------------------------------
 */

static void
CompileExprTree(
    Tcl_Interp *interp,
    OpNode *nodes,
    Tcl_Size index,
    Tcl_Obj *const **litObjvPtr,
    Tcl_Obj *const *funcObjv,
    Tcl_Token *tokenPtr,
    CompileEnv *envPtr,
    bool optimize)
{
    OpNode *nodePtr = nodes + index;
    OpNode *rootPtr = nodePtr;
    int numWords = 0;
    JumpList *jumpPtr = NULL;
    bool convert = true;

    /*
     * TIP 282: "name = value" in a procedure, where name is a compiled local
     * variable: the name is not pushed, and the ASSIGN node stores the
     * value in the local (storeScalar). These maps give the local of each
     * such ASSIGN node.
     */

    enum { ASSIGN_MAX = 32 };
    Tcl_Size assignNode[ASSIGN_MAX], assignLocal[ASSIGN_MAX];
    int nAssign = 0;

    /*
     * TIP 759: "(a, b) = value": the first literal of each such ASSIGN node,
     * where its leaf names begin.
     */

    Tcl_Size tupleNode[ASSIGN_MAX];
    Tcl_Obj *const *tupleLit[ASSIGN_MAX];
    int nTupleLit = 0;

    while (1) {
	int next;
	JumpList *freePtr, *newJump;

	if (nodePtr->mark == MARK_LEFT) {
	    next = nodePtr->left;

	    if (nodePtr->lexeme == QUESTION) {
		convert = true;
	    }
	    if ((nodePtr->lexeme == ASSIGN) && (TupleRoot(nodes, next) >= 0)
		    && (nTupleLit < ASSIGN_MAX)) {
		int nNames = 0;

		tupleNode[nTupleLit] = nodePtr - nodes;
		tupleLit[nTupleLit++] = *litObjvPtr;
		if ((envPtr->procPtr != NULL) && TupleNamesOnly(nodes, next)
			&& TupleLocalNames(nodes, next, *litObjvPtr, &nNames)) {
		    /*
		     * Every name is a compiled local: tupleAssign stores by
		     * index and never reads the list of names. It is not
		     * built at run time: an empty literal takes its place on
		     * the stack, and its literals are skipped.
		     */

		    PUSH(	"");
		    *litObjvPtr += nNames;
		    nodePtr->mark++;
		    continue;
		}
	    }
	} else if (nodePtr->mark == MARK_RIGHT) {
	    next = nodePtr->right;

	    switch (nodePtr->lexeme) {
	    case UNARY_USER:
	    case BINARY_USER: {
		/*
		 * TIP 759: "\name": the command tcl::mathop::name, resolved
		 * as the functions of tcl::mathfunc. For the binary form, the
		 * left operand is already on the stack: the name goes below
		 * it.
		 */

		Tcl_Obj *cmdName;

		TclNewLiteralStringObj(cmdName, "tcl::mathop::");
		Tcl_AppendObjToObj(cmdName, *funcObjv);
		funcObjv++;
		PUSH_OBJ_FLAGS(cmdName, LITERAL_CMD_NAME);
		if (nodePtr->lexeme == BINARY_USER) {
		    OP4(	REVERSE, 2);
		}
		break;
	    }
	    case FUNCTION: {
		Tcl_Obj *cmdName;

		if (HasExpandedArg(nodes, nodes[nodePtr->right].right)) {
		    /* TIP 759: an argument is expanded: {*} */
		    TclStartExpanding(envPtr);
		}
		TclNewLiteralStringObj(cmdName, "tcl::mathfunc::");
		Tcl_AppendObjToObj(cmdName, *funcObjv);
		funcObjv++;
		PUSH_OBJ_FLAGS(cmdName, LITERAL_CMD_NAME);

		/*
		 * Start a count of the number of words in this function
		 * command invocation. In case there's already a count in
		 * progress (nested functions), save it in our unused "left"
		 * field for restoring later.
		 */

		nodePtr->left = numWords;
		numWords = 2;	/* Command plus one argument */
		break;
	    }
	    case LIST:
		/*
		 * TIP 759: start a count of the number of elements of this
		 * list. In case there's already a count in progress (nested
		 * functions or lists), save it in our unused "left" field
		 * for restoring later.
		 */

		nodePtr->left = numWords;
		numWords = 1;
		if (HasExpandedArg(nodes, nodes[nodePtr->right].right)) {
		    /*
		     * An element is expanded, {*}: the list is built by the
		     * command list, invoked with expansion.
		     */

		    Tcl_Obj *cmdName;

		    TclStartExpanding(envPtr);
		    TclNewLiteralStringObj(cmdName, "::list");
		    PUSH_OBJ_FLAGS(cmdName, LITERAL_CMD_NAME);
		    numWords = 2;
		}
		break;
	    case START_LIST:
		/*
		 * TIP 759: the whole expression is a list "a, b, ...".
		 */

		numWords = 1;
		if (HasExpandedArg(nodes, nodePtr->right)) {
		    /*
		     * An element is expanded, {*}: the list is built by the
		     * command list, invoked with expansion.
		     */

		    Tcl_Obj *cmdName;

		    TclStartExpanding(envPtr);
		    TclNewLiteralStringObj(cmdName, "::list");
		    PUSH_OBJ_FLAGS(cmdName, LITERAL_CMD_NAME);
		    numWords = 2;
		}
		break;
	    case QUESTION:
		newJump = (JumpList *)TclStackAlloc(interp, sizeof(JumpList));
		newJump->next = jumpPtr;
		jumpPtr = newJump;
		TclEmitForwardJump(envPtr, TCL_FALSE_JUMP, &jumpPtr->jump);
		break;
	    case COLON:
		newJump = (JumpList *)TclStackAlloc(interp, sizeof(JumpList));
		newJump->next = jumpPtr;
		jumpPtr = newJump;
		TclEmitForwardJump(envPtr, TCL_UNCONDITIONAL_JUMP,
			&jumpPtr->jump);
		STKDELTA(-1);
		if (convert) {
		    jumpPtr->jump.jumpType = TCL_TRUE_JUMP;
		}
		convert = true;
		break;
	    case AND:
	    case OR:
		newJump = (JumpList *)TclStackAlloc(interp, sizeof(JumpList));
		newJump->next = jumpPtr;
		jumpPtr = newJump;
		TclEmitForwardJump(envPtr, (nodePtr->lexeme == AND)
			?  TCL_FALSE_JUMP : TCL_TRUE_JUMP, &jumpPtr->jump);
		break;
	    case SEPARATOR:
		/*
		 * TIP 282: the value of the left operand is discarded.
		 */

		OP(		POP);
		break;
	    }
	} else {
	    Tcl_Size target;
	    Tcl_BytecodeLabel pc1, pc2;

	    switch (nodePtr->lexeme) {
	    case START_LIST:
		/*
		 * TIP 759: build the list. It is not converted to a number.
		 */

		if (HasExpandedArg(nodes, nodePtr->right)) {
		    INVOKE4(	INVOKE_EXPANDED, numWords);
		} else {
		    OP4(	LIST, numWords);
		}
		break;
	    case START:
	    case QUESTION:
		if (convert && (nodePtr == rootPtr)) {
		    OP(		TRY_CVT_TO_NUMERIC);
		}
		break;
	    case ASSIGN: {
		int d;

		if (TupleRoot(nodes, nodePtr->left) >= 0) {
		    /*
		     * TIP 759: tuple assignment "(a, (b, c), d) = value": the
		     * stack holds the (nested) list of names, or "", and the
		     * value. tupleAssign stores each leaf (lindex semantics:
		     * a missing element gives "") and leaves the value.
		     */

		    int path[TUPLE_MAX_DEPTH], counter = 0, t, nameIdx = 0;
		    Tcl_Obj *paths = Tcl_NewListObj(0, NULL);
		    Tcl_Obj *const *names = NULL;
		    Tcl_Size length;
		    const char *bytes;

		    for (t = 0; t < nTupleLit; t++) {
			if (tupleNode[t] == nodePtr - nodes) {
			    break;
			}
		    }
		    if (t < nTupleLit && TupleNamesOnly(nodes, nodePtr->left)) {
			names = tupleLit[t];
		    }
		    Tcl_IncrRefCount(paths);
		    CollectTuplePaths(nodes, TupleRoot(nodes, nodePtr->left),
			    path, 0, &counter, 1, paths, envPtr, names, &nameIdx);
		    bytes = TclGetStringFromObj(paths, &length);
		    PushLiteral(envPtr, bytes, length);
		    Tcl_DecrRefCount(paths);
		    OP(		TUPLE_ASSIGN);
		    break;
		}
		for (d = 0; d < nAssign; d++) {
		    if (assignNode[d] == nodePtr - nodes) {
			break;
		    }
		}
		if (d < nAssign) {
		    OP4(	STORE_SCALAR, assignLocal[d]);
		} else {
		    OP(		STORE_STK);
		}
		break;
	    }
	    case SEPARATOR:		/* TIP 282: the value is the right
				 * operand's */
	    case NULL_FUNC:
	    case OPEN_PAREN:

		/* do nothing */
		break;
	    case LIST:
		/*
		 * TIP 759: build the list (a, b, ...) from its elements, then
		 * restore any saved numWords value. A list is not converted
		 * to a number.
		 */

		if (HasExpandedArg(nodes, nodes[nodePtr->right].right)) {
		    INVOKE4(	INVOKE_EXPANDED, numWords);
		} else {
		    OP4(	LIST, numWords);
		}
		numWords = nodePtr->left;
		convert = false;
		break;
	    case EXPAND:
		/*
		 * TIP 759: {*}: the elements of the value are arguments of
		 * the function (or elements of the list) being built.
		 */

		OP4(		EXPAND_STKTOP, envPtr->currStackDepth);
		break;
	    case UNARY_USER:
		INVOKE4(	INVOKE_STK, 2);
		convert = true;
		break;
	    case BINARY_USER:
		INVOKE4(	INVOKE_STK, 3);
		convert = true;
		break;
	    case FUNCTION:
		/*
		 * Use the numWords count we've kept to invoke the function
		 * command with the correct number of arguments.
		 */

		if (HasExpandedArg(nodes, nodes[nodePtr->right].right)) {
		    INVOKE4(	INVOKE_EXPANDED, numWords);
		} else {
		    INVOKE4(	INVOKE_STK, numWords);
		}

		/*
		 * Restore any saved numWords value.
		 */

		numWords = nodePtr->left;
		convert = true;
		break;
	    case COMMA:
		/*
		 * Each comma implies another function argument.
		 */

		numWords++;
		break;
	    case COLON:
		CLANG_ASSERT(jumpPtr);
		if (jumpPtr->jump.jumpType == TCL_TRUE_JUMP) {
		    jumpPtr->jump.jumpType = TCL_UNCONDITIONAL_JUMP;
		    convert = true;
		}
		target = jumpPtr->jump.codeOffset + 5;
		TclFixupForwardJumpToHere(envPtr, &jumpPtr->jump);
		freePtr = jumpPtr;
		jumpPtr = jumpPtr->next;
		TclStackFree(interp, freePtr);
		TclFixupForwardJump(envPtr, &jumpPtr->jump,
			target - jumpPtr->jump.codeOffset);

		freePtr = jumpPtr;
		jumpPtr = jumpPtr->next;
		TclStackFree(interp, freePtr);
		break;
	    case AND:
	    case OR:
		CLANG_ASSERT(jumpPtr);
		if (nodePtr->lexeme == AND) {
		    FWDJUMP(	JUMP_FALSE, pc1);
		} else {
		    FWDJUMP(	JUMP_TRUE, pc1);
		}
		PUSH_STRING(	(nodePtr->lexeme == AND) ? "1" : "0");
		FWDJUMP(	JUMP, pc2);
		STKDELTA(-1);
		FWDLABEL(pc1);
		TclFixupForwardJumpToHere(envPtr, &jumpPtr->jump);
		PUSH_STRING(	(nodePtr->lexeme == AND) ? "0" : "1");
		FWDLABEL(pc2);
		convert = false;
		freePtr = jumpPtr;
		jumpPtr = jumpPtr->next;
		TclStackFree(interp, freePtr);
		break;
	    default:
		TclEmitOpcode(instruction[nodePtr->lexeme], envPtr);
		convert = false;
		break;
	    }
	    if (nodePtr == rootPtr) {
		/* We're done */

		return;
	    }
	    nodePtr = nodes + nodePtr->parent;
	    continue;
	}

	nodePtr->mark++;
	switch (next) {
	case OT_EMPTY:
	    numWords = 1;	/* No arguments, so just the command */
	    break;
	case OT_LITERAL: {
	    Tcl_Obj *const *litObjv = *litObjvPtr;
	    Tcl_Obj *literal = *litObjv;

	    if ((nodePtr->lexeme == ASSIGN) && (nodePtr->mark == MARK_RIGHT)
		    && (envPtr->procPtr != NULL) && (nAssign < ASSIGN_MAX)
		    && SimpleLocalName(literal)) {
		/*
		 * TIP 282: the name in "name = value", in a procedure: a
		 * compiled local, stored by its index; the name is not
		 * pushed.
		 */

		Tcl_Size length;
		const char *name = TclGetStringFromObj(literal, &length);
		Tcl_Size local = TclFindCompiledLocal(name, length, 1, envPtr);

		if (local >= 0) {
		    assignNode[nAssign] = nodePtr - nodes;
		    assignLocal[nAssign++] = local;
		    (*litObjvPtr)++;
		    break;
		}
	    }
	    if (optimize) {
		int idx = PUSH_OBJ_FLAGS(literal, 0);
		Tcl_Obj *objPtr = TclFetchLiteral(envPtr, idx);

		if ((objPtr->typePtr == NULL) && (literal->typePtr != NULL)) {
		    /*
		     * Would like to do this:
		     *
		     * lePtr->objPtr = literal;
		     * Tcl_IncrRefCount(literal);
		     * Tcl_DecrRefCount(objPtr);
		     *
		     * However, the design of the "global" and "local"
		     * LiteralTable does not permit the value of lePtr->objPtr
		     * to change. So rather than replace lePtr->objPtr, we do
		     * surgery to transfer our desired internalrep into it.
		     */

		    objPtr->typePtr = literal->typePtr;
		    objPtr->internalRep = literal->internalRep;
		    literal->typePtr = NULL;
		}
	    } else {
		/*
		 * When optimize==false, we know the expression is a one-off and
		 * there's nothing to be gained from sharing literals when
		 * they won't live long, and the copies we have already have
		 * an appropriate internalrep. In this case, skip literal
		 * registration that would enable sharing, and use the routine
		 * that preserves internalreps.
		 */

		PUSH_OBJ(	literal);
	    }
	    (*litObjvPtr)++;
	    break;
	}
	case OT_TOKENS:
	    CompileTokens(envPtr, tokenPtr, interp);
	    tokenPtr += tokenPtr->numComponents + 1;
	    break;
	default:
	    if (optimize && nodes[next].constant) {
		Tcl_InterpState save = Tcl_SaveInterpState(interp, TCL_OK);

		if (ExecConstantExprTree(interp, nodes, next, litObjvPtr)
			== TCL_OK) {
		    int idx;
		    Tcl_Obj *objPtr = Tcl_GetObjResult(interp);

		    /*
		     * Don't generate a string rep, but if we have one
		     * already, then use it to share via the literal table.
		     */

		    if (TclHasStringRep(objPtr)) {
			Tcl_Obj *tableValue;
			Tcl_Size numBytes;
			const char *bytes
				= TclGetStringFromObj(objPtr, &numBytes);

			idx = TclRegisterLiteral(envPtr, bytes, numBytes, 0);
			tableValue = TclFetchLiteral(envPtr, idx);
			if ((tableValue->typePtr == NULL) &&
				(objPtr->typePtr != NULL)) {
			    /*
			     * Same internalrep surgery as for OT_LITERAL.
			     */

			    tableValue->typePtr = objPtr->typePtr;
			    tableValue->internalRep = objPtr->internalRep;
			    objPtr->typePtr = NULL;
			}
		    } else {
			idx = TclAddLiteralObj(envPtr, objPtr, NULL);
		    }
		    TclEmitPush(idx, envPtr);
		} else {
		    TclCompileSyntaxError(interp, envPtr);
		}
		Tcl_RestoreInterpState(interp, save);
		convert = false;
	    } else {
		nodePtr = nodes + next;
	    }
	}
    }
}

/*
 *----------------------------------------------------------------------
 *
 * TclSingleOpCmd --
 *
 *	Implements the commands: ~, !, <<, >>, %, !=, ne, in, ni
 *	in the ::tcl::mathop namespace.  These commands have no
 *	extension to arbitrary arguments; they accept only exactly one
 *	or exactly two arguments as suitable for the operator.
 *
 * Results:
 *	A standard Tcl return code and result left in interp.
 *
 * Side effects:
 *	None.
 *
 *----------------------------------------------------------------------
 */

int
TclSingleOpCmd(
    void *clientData,
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const *objv)
{
    TclOpCmdClientData *occdPtr = (TclOpCmdClientData *)clientData;
    unsigned char lexeme;
    OpNode nodes[2];
    Tcl_Obj *const *litObjv = objv + 1;

    if (objc != 1 + occdPtr->numArgs) {
	Tcl_WrongNumArgs(interp, 1, objv, occdPtr->expected);
	return TCL_ERROR;
    }

    ParseLexeme(occdPtr->op, strlen(occdPtr->op), &lexeme, NULL);
    nodes[0].lexeme = START;
    nodes[0].mark = MARK_RIGHT;
    nodes[0].right = 1;
    nodes[1].lexeme = lexeme;
    if (objc == 2) {
	nodes[1].mark = MARK_RIGHT;
    } else {
	nodes[1].mark = MARK_LEFT;
	nodes[1].left = OT_LITERAL;
    }
    nodes[1].right = OT_LITERAL;
    nodes[1].parent = 0;

    return ExecConstantExprTree(interp, nodes, 0, &litObjv);
}

/*
 *----------------------------------------------------------------------
 *
 * TclSortingOpCmd --
 *
 *	Implements the commands:
 *		<, <=, >, >=, ==, eq, lt, le, gt, ge
 *	in the ::tcl::mathop namespace. These commands are defined for
 *	arbitrary number of arguments by computing the AND of the base
 *	operator applied to all neighbor argument pairs.
 *
 * Results:
 *	A standard Tcl return code and result left in interp.
 *
 * Side effects:
 *	None.
 *
 *----------------------------------------------------------------------
 */

int
TclSortingOpCmd(
    void *clientData,
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const *objv)
{
    int code = TCL_OK;

    if (objc < 3) {
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(1));
    } else {
	TclOpCmdClientData *occdPtr = (TclOpCmdClientData *)clientData;
	Tcl_Obj **litObjv = (Tcl_Obj **)TclStackAlloc(interp,
		2 * (objc-2) * sizeof(Tcl_Obj *));
	OpNode *nodes = (OpNode *)TclStackAlloc(interp,
		2 * (objc-2) * sizeof(OpNode));
	unsigned char lexeme;
	Tcl_Size i;
	int lastAnd = 1;
	Tcl_Obj *const *litObjPtrPtr = litObjv;

	ParseLexeme(occdPtr->op, strlen(occdPtr->op), &lexeme, NULL);

	litObjv[0] = objv[1];
	nodes[0].lexeme = START;
	nodes[0].mark = MARK_RIGHT;
	for (i=2; i<objc-1; i++) {
	    Tcl_Size j = 2 * (i - 1);
	    litObjv[j - 1] = objv[i];
	    nodes[j - 1].lexeme = lexeme;
	    nodes[j - 1].mark = MARK_LEFT;
	    nodes[j - 1].left = OT_LITERAL;
	    nodes[j - 1].right = OT_LITERAL;

	    litObjv[j] = objv[i];
	    nodes[j].lexeme = AND;
	    nodes[j].mark = MARK_LEFT;
	    nodes[j].left = lastAnd;
	    nodes[lastAnd].parent = 2*((int)i-1);

	    nodes[2*(i-1)].right = 2*((int)i-1)+1;
	    nodes[2*(i-1)+1].parent= 2*((int)i-1);

	    lastAnd = 2*((int)i-1);
	}
	litObjv[2 * (objc - 2) - 1] = objv[objc - 1];

	nodes[2 * (objc - 2) - 1].lexeme = lexeme;
	nodes[2 * (objc - 2) - 1].mark = MARK_LEFT;
	nodes[2 * (objc - 2) - 1].left = OT_LITERAL;
	nodes[2 * (objc - 2) - 1].right = OT_LITERAL;

	nodes[0].right = lastAnd;
	nodes[lastAnd].parent = 0;

	code = ExecConstantExprTree(interp, nodes, 0, &litObjPtrPtr);

	TclStackFree(interp, nodes);
	TclStackFree(interp, litObjv);
    }
    return code;
}

/*
 *----------------------------------------------------------------------
 *
 * TclVariadicOpCmd --
 *
 *	Implements the commands: +, *, &, |, ^, **
 *	in the ::tcl::mathop namespace. These commands are defined for
 *	arbitrary number of arguments by repeatedly applying the base
 *	operator with suitable associative rules. When fewer than two
 *	arguments are provided, suitable identity values are returned.
 *
 * Results:
 *	A standard Tcl return code and result left in interp.
 *
 * Side effects:
 *	None.
 *
 *----------------------------------------------------------------------
 */

int
TclVariadicOpCmd(
    void *clientData,
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const *objv)
{
    TclOpCmdClientData *occdPtr = (TclOpCmdClientData *)clientData;
    unsigned char lexeme;
    int code;

    if (objc < 2) {
	Tcl_SetObjResult(interp, Tcl_NewWideIntObj(occdPtr->identity));
	return TCL_OK;
    }

    ParseLexeme(occdPtr->op, strlen(occdPtr->op), &lexeme, NULL);
    lexeme |= BINARY;

    if (objc == 2) {
	Tcl_Obj *litObjv[2];
	OpNode nodes[2];
	int decrMe = 0;
	Tcl_Obj *const *litObjPtrPtr = litObjv;

	if (lexeme == EXPON) {
	    TclNewIntObj(litObjv[1], occdPtr->identity);
	    Tcl_IncrRefCount(litObjv[1]);
	    decrMe = 1;
	    litObjv[0] = objv[1];
	    nodes[0].lexeme = START;
	    nodes[0].mark = MARK_RIGHT;
	    nodes[0].right = 1;
	    nodes[1].lexeme = lexeme;
	    nodes[1].mark = MARK_LEFT;
	    nodes[1].left = OT_LITERAL;
	    nodes[1].right = OT_LITERAL;
	    nodes[1].parent = 0;
	} else {
	    if (lexeme == DIVIDE) {
		TclNewDoubleObj(litObjv[0], 1.0);
	    } else {
		TclNewIntObj(litObjv[0], occdPtr->identity);
	    }
	    Tcl_IncrRefCount(litObjv[0]);
	    litObjv[1] = objv[1];
	    nodes[0].lexeme = START;
	    nodes[0].mark = MARK_RIGHT;
	    nodes[0].right = 1;
	    nodes[1].lexeme = lexeme;
	    nodes[1].mark = MARK_LEFT;
	    nodes[1].left = OT_LITERAL;
	    nodes[1].right = OT_LITERAL;
	    nodes[1].parent = 0;
	}

	code = ExecConstantExprTree(interp, nodes, 0, &litObjPtrPtr);

	Tcl_DecrRefCount(litObjv[decrMe]);
	return code;
    } else {
	Tcl_Obj *const *litObjv = objv + 1;
	OpNode *nodes = (OpNode *)TclStackAlloc(interp,
		(objc - 1) * sizeof(OpNode));
	Tcl_Size i;
	int lastOp = OT_LITERAL;

	nodes[0].lexeme = START;
	nodes[0].mark = MARK_RIGHT;
	if (lexeme == EXPON) {
	    for (i=objc-2; i>0; i--) {
		nodes[i].lexeme = lexeme;
		nodes[i].mark = MARK_LEFT;
		nodes[i].left = OT_LITERAL;
		nodes[i].right = lastOp;
		if (lastOp >= 0) {
		    nodes[lastOp].parent = (int)i;
		}
		lastOp = (int)i;
	    }
	} else {
	    for (i=1; i<objc-1; i++) {
		nodes[i].lexeme = lexeme;
		nodes[i].mark = MARK_LEFT;
		nodes[i].left = lastOp;
		if (lastOp >= 0) {
		    nodes[lastOp].parent = (int)i;
		}
		nodes[i].right = OT_LITERAL;
		lastOp = (int)i;
	    }
	}
	nodes[0].right = lastOp;
	nodes[lastOp].parent = 0;

	code = ExecConstantExprTree(interp, nodes, 0, &litObjv);

	TclStackFree(interp, nodes);
	return code;
    }
}

/*
 *----------------------------------------------------------------------
 *
 * TclNoIdentOpCmd --
 *
 *	Implements the commands: -, /
 *	in the ::tcl::mathop namespace. These commands are defined for
 *	arbitrary non-zero number of arguments by repeatedly applying the base
 *	operator with suitable associative rules. When no arguments are
 *	provided, an error is raised.
 *
 * Results:
 *	A standard Tcl return code and result left in interp.
 *
 * Side effects:
 *	None.
 *
 *----------------------------------------------------------------------
 */

int
TclNoIdentOpCmd(
    void *clientData,
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const *objv)
{
    TclOpCmdClientData *occdPtr = (TclOpCmdClientData *)clientData;

    if (objc < 2) {
	Tcl_WrongNumArgs(interp, 1, objv, occdPtr->expected);
	return TCL_ERROR;
    }
    return TclVariadicOpCmd(clientData, interp, objc, objv);
}

/*
 * Local Variables:
 * mode: c
 * c-basic-offset: 4
 * fill-column: 78
 * End:
 */

/*
 *----------------------------------------------------------------------
 *
 * Canonical expression trees --
 *
 *	The command ::tcl::unsupported::exprtree parses an expression and
 *	returns its tree as nested lists, each node of three elements with
 *	the operator in the center:
 *
 *	    {}			none: the left side of a unary operator, the
 *				arguments of f()
 *	    LEAF		a leaf, always one list element: a canonical
 *				operand form ${x}, {x y}, 16, "[cmd]", or the
 *				bare name of a variable to assign
 *	    {LEFT op RIGHT}	a node
 *
 *	A unary operator is {{} op X}, a function call {{} name ARGS}, a
 *	user operator \name, a list {{} () ELEMENTS}, the ternary
 *	{C ? {A : B}}. ARGS and ELEMENTS are a chain of "," nodes, a single
 *	operand, or none. Parentheses disappear: the tree gives the order of
 *	the operations.
 *
 *----------------------------------------------------------------------
 */

/*
 * The text of an operator, from its lexeme.
 */

static const char *
OperatorText(
    unsigned char lexeme)
{
    switch (lexeme) {
    case UNARY_PLUS:	case BINARY_PLUS:	return "+";
    case UNARY_MINUS:	case BINARY_MINUS:	return "-";
    case NOT:		return "!";
    case BIT_NOT:	return "~";
    case EXPAND:	return "{*}";
    case COMMA:		return ",";
    case MULT:		return "*";
    case DIVIDE:	return "/";
    case MOD:		return "%";
    case LESS:		return "<";
    case GREATER:	return ">";
    case BIT_AND:	return "&";
    case BIT_XOR:	return "^";
    case BIT_OR:	return "|";
    case QUESTION:	return "?";
    case COLON:		return ":";
    case LEFT_SHIFT:	return "<<";
    case RIGHT_SHIFT:	return ">>";
    case LEQ:		return "<=";
    case GEQ:		return ">=";
    case EQUAL:		return "==";
    case NEQ:		return "!=";
    case AND:		return "&&";
    case OR:		return "||";
    case STREQ:		return "eq";
    case STRNEQ:	return "ne";
    case EXPON:		return "**";
    case IN_LIST:	return "in";
    case NOT_IN_LIST:	return "ni";
    case STR_LT:	return "lt";
    case STR_GT:	return "gt";
    case STR_LEQ:	return "le";
    case STR_GEQ:	return "ge";
    case SEPARATOR:	return ";";
    case ASSIGN:	return "=";
    default:		return NULL;
    }
}

/*
 * A new string object prefix + bytes + suffix, if that string is exactly
 * one list element; NULL otherwise.
 */

static Tcl_Obj *
SingleElement(
    const char *prefix,
    const char *bytes,
    Tcl_Size length,
    const char *suffix)
{
    Tcl_Obj *objPtr = Tcl_NewStringObj(prefix, TCL_AUTO_LENGTH);
    Tcl_Obj *testPtr;
    Tcl_Size count;
    int code;

    Tcl_AppendToObj(objPtr, bytes, length);
    Tcl_AppendToObj(objPtr, suffix, TCL_AUTO_LENGTH);

    /*
     * Test on a copy: the leaf stays a pure string.
     */

    testPtr = Tcl_DuplicateObj(objPtr);
    Tcl_IncrRefCount(testPtr);
    code = TclListObjLength(NULL, testPtr, &count);
    Tcl_DecrRefCount(testPtr);
    if ((code == TCL_OK) && (count == 1)) {
	return objPtr;
    }
    Tcl_DecrRefCount(objPtr);
    return NULL;
}

/*
 * The canonical form of a literal leaf. In the target of an assignment, a
 * literal is the bare name of a variable; elsewhere it is a number, kept
 * as it is, or a boolean, braced.
 */

static Tcl_Obj *
CanonicalLiteral(
    Tcl_Obj *literal,
    bool isName)
{
    Tcl_Size length;
    const char *bytes = TclGetStringFromObj(literal, &length);
    void *cd;
    int type;

    if (isName || (Tcl_GetNumberFromObj(NULL, literal, &cd, &type) == TCL_OK)) {
	return SingleElement("", bytes, length, "");
    }
    return SingleElement("{", bytes, length, "}");
}

/*
 * The canonical form of a leaf made of tokens: the word token and its
 * components.
 */

static Tcl_Obj *
CanonicalTokens(
    Tcl_Token *tokenPtr)
{
    const char *src = tokenPtr->start;
    Tcl_Size size = tokenPtr->size;
    Tcl_Token *firstPtr = tokenPtr + 1;
    Tcl_Obj *objPtr = NULL;

    if ((tokenPtr->numComponents == 1)
	    && (firstPtr->type == TCL_TOKEN_CMD_IN_EXPR)) {
	/*
	 * TIP 759: a raw command: "[cmd]".
	 */

	return SingleElement("\"[", src, size, "]\"");
    }
    switch (src[0]) {
    case '{':
	/*
	 * Braced: no substitution, already one element.
	 */

	return SingleElement("", src, size, "");
    case '[':
	/*
	 * Command or expression substitution: "[...]", whose value is the
	 * value of the substitution.
	 */

	return SingleElement("\"", src, size, "\"");
    case '$':
	if ((tokenPtr->numComponents == 2)
		&& (firstPtr->type == TCL_TOKEN_VARIABLE)
		&& (firstPtr->numComponents == 1)) {
	    /*
	     * A scalar: ${name}, if the name holds no "}".
	     */

	    Tcl_Token *namePtr = firstPtr + 1;

	    if (memchr(namePtr->start, '}', namePtr->size) == NULL) {
		objPtr = SingleElement("${", namePtr->start, namePtr->size,
			"}");
		if (objPtr == NULL) {
		    objPtr = SingleElement("\"${", namePtr->start,
			    namePtr->size, "}\"");
		}
		if (objPtr != NULL) {
		    return objPtr;
		}
	    }
	}

	/*
	 * An array element, or a name with a "}": the source, quoted if it
	 * is not one element.
	 */

	objPtr = SingleElement("", src, size, "");
	if (objPtr == NULL) {
	    objPtr = SingleElement("\"", src, size, "\"");
	}
	return objPtr;
    default:
	/*
	 * Quoted: "...", one element.
	 */

	return SingleElement("", src, size, "");
    }
}

/*
 * The stack of the subtrees built.
 */

typedef struct {
    Tcl_Obj **items;
    Tcl_Size used;
    Tcl_Size avail;
} TreeStack;

static void
TreePush(
    TreeStack *stackPtr,
    Tcl_Obj *objPtr)
{
    if (stackPtr->used == stackPtr->avail) {
	stackPtr->avail = (stackPtr->avail == 0) ? 16 : 2 * stackPtr->avail;
	stackPtr->items = (Tcl_Obj **)Tcl_Realloc(stackPtr->items,
		stackPtr->avail * sizeof(Tcl_Obj *));
    }
    Tcl_IncrRefCount(objPtr);
    stackPtr->items[stackPtr->used++] = objPtr;
}

/*
 * Replaces the top count subtrees of the stack by the node made of them:
 * {left op right} (count 2), or {{} op right} (count 1).
 */

static void
TreeReduce(
    TreeStack *stackPtr,
    int count,
    Tcl_Obj *opPtr)
{
    Tcl_Obj *objv[3];
    Tcl_Obj *nodePtr;

    objv[2] = stackPtr->items[--stackPtr->used];
    if (count == 2) {
	objv[0] = stackPtr->items[--stackPtr->used];
    } else {
	TclNewObj(objv[0]);
	Tcl_IncrRefCount(objv[0]);
    }
    objv[1] = opPtr;
    nodePtr = Tcl_NewListObj(3, objv);
    Tcl_DecrRefCount(objv[0]);
    Tcl_DecrRefCount(objv[2]);
    TreePush(stackPtr, nodePtr);
}

static void
TreeFree(
    TreeStack *stackPtr)
{
    while (stackPtr->used > 0) {
	Tcl_DecrRefCount(stackPtr->items[--stackPtr->used]);
    }
    Tcl_Free(stackPtr->items);
}

/*
 * Builds the tree of the parse: nodes, literals, function names and
 * tokens, as given by ParseExpr(). Like CompileExprTree(), the traversal
 * is not recursive: an expression of any depth is safe for the C stack.
 */

static int
BuildExprTree(
    Tcl_Interp *interp,
    OpNode *nodes,
    Tcl_Obj *const *litObjv,
    Tcl_Obj *const *funcObjv,
    Tcl_Token *tokenPtr)
{
    OpNode *nodePtr = nodes;
    TreeStack stack = {NULL, 0, 0};
    int targetLevel = 0;	/* > 0 in the target of an assignment */
    Tcl_Size funcIndex = 0;

    while (1) {
	int next;
	Tcl_Obj *leafPtr;

	if (nodePtr->mark == MARK_LEFT) {
	    next = nodePtr->left;
	    if (nodePtr->lexeme == ASSIGN) {
		targetLevel++;
	    }
	} else if (nodePtr->mark == MARK_RIGHT) {
	    next = nodePtr->right;
	    switch (nodePtr->lexeme) {
	    case ASSIGN:
		targetLevel--;
		break;
	    case FUNCTION:
	    case UNARY_USER:
	    case BINARY_USER:
		/*
		 * The names are in the order of parsing: keep the index of
		 * this one in the left field, no longer used.
		 */

		nodePtr->left = funcIndex++;
		break;
	    }
	} else {
	    Tcl_Obj *opPtr;

	    switch (nodePtr->lexeme) {
	    case START:
	    case OPEN_PAREN:
	    case NULL_FUNC:
		/*
		 * No node: the operand stays as it is.
		 */

		break;
	    case START_LIST:
	    case LIST:
		TreeReduce(&stack, 1, Tcl_NewStringObj("()", 2));
		break;
	    case FUNCTION:
		TreeReduce(&stack, 1, funcObjv[nodePtr->left]);
		break;
	    case UNARY_USER:
	    case BINARY_USER:
		opPtr = Tcl_NewStringObj("\\", 1);
		Tcl_AppendObjToObj(opPtr, funcObjv[nodePtr->left]);
		TreeReduce(&stack,
			(nodePtr->lexeme == BINARY_USER) ? 2 : 1, opPtr);
		break;
	    default:
		TreeReduce(&stack, ((nodePtr->lexeme & NODE_TYPE) == BINARY)
			? 2 : 1, Tcl_NewStringObj(
			OperatorText(nodePtr->lexeme), TCL_AUTO_LENGTH));
		break;
	    }
	    if (nodePtr == nodes) {
		break;
	    }
	    nodePtr = nodes + nodePtr->parent;
	    continue;
	}

	nodePtr->mark++;
	switch (next) {
	case OT_EMPTY:
	    TclNewObj(leafPtr);
	    TreePush(&stack, leafPtr);
	    break;
	case OT_LITERAL:
	    leafPtr = CanonicalLiteral(*litObjv, targetLevel > 0);
	    if (leafPtr == NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"operand \"%s\" has no canonical form",
			TclGetString(*litObjv)));
		goto error;
	    }
	    litObjv++;
	    TreePush(&stack, leafPtr);
	    break;
	case OT_TOKENS:
	    leafPtr = CanonicalTokens(tokenPtr);
	    if (leafPtr == NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"operand \"%.*s\" has no canonical form",
			(int)tokenPtr->size, tokenPtr->start));
		goto error;
	    }
	    tokenPtr += tokenPtr->numComponents + 1;
	    TreePush(&stack, leafPtr);
	    break;
	default:
	    nodePtr = nodes + next;
	}
    }

    Tcl_SetObjResult(interp, stack.items[0]);
    TreeFree(&stack);
    return TCL_OK;

  error:
    Tcl_SetErrorCode(interp, "TCL", "PARSE", "EXPR", "NOCANONICAL", (char *)NULL);
    TreeFree(&stack);
    return TCL_ERROR;
}

/*
 *----------------------------------------------------------------------
 *
 * TclExprTreeObjCmd --
 *
 *	Implements ::tcl::unsupported::exprtree expression: the canonical
 *	tree of an expression, see above.
 *
 * Results:
 *	A standard Tcl result.
 *
 * Side effects:
 *	None: the expression is parsed, never evaluated.
 *
 *----------------------------------------------------------------------
 */

int
TclExprTreeObjCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[])
{
    OpNode *opTree = NULL;
    Tcl_Obj *litList, *funcList;
    Tcl_Parse *parsePtr;
    const char *bytes;
    Tcl_Size length;
    int code;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "expression");
	return TCL_ERROR;
    }
    bytes = TclGetStringFromObj(objv[1], &length);
    parsePtr = (Tcl_Parse *)TclStackAlloc(interp, sizeof(Tcl_Parse));
    TclNewObj(litList);
    TclNewObj(funcList);
    Tcl_IncrRefCount(litList);
    Tcl_IncrRefCount(funcList);

    /*
     * Parse only: braced and quoted words keep their tokens, and so their
     * source text.
     */

    code = ParseExpr(interp, bytes, length, &opTree, litList, funcList,
	    parsePtr, true /* parseOnly */, NULL);
    if (code == TCL_OK) {
	Tcl_Size count;
	Tcl_Obj **litObjv, **funcObjv;

	TclListObjGetElements(NULL, litList, &count, &litObjv);
	TclListObjGetElements(NULL, funcList, &count, &funcObjv);
	code = BuildExprTree(interp, opTree, litObjv, funcObjv,
		parsePtr->tokenPtr);
    }
    Tcl_FreeParse(parsePtr);
    TclStackFree(interp, parsePtr);
    Tcl_DecrRefCount(funcList);
    Tcl_DecrRefCount(litList);
    Tcl_Free(opTree);
    return code;
}
