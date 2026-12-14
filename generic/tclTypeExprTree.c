/*
 * tclTypeExprTree.c --
 *
 *	L'arbre canonique des expressions : le bloc à plat (CETree) et
 *	::tcl::expr::parse, format, literal. Destiné au noyau (lot 759,
 *	patch 9) ; d'ici là, lu par tclTypeMap.c et tclTypeStraight.c.
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypesInt.h"
#include "tclCompile.h"
#include "tclTomMath.h"
#include <ctype.h>
#include <stddef.h>
#include <math.h>
#include "tclTypesLocal.h"

/* (l'arbre canonique à plat, plus bas, en a besoin) */
static Tcl_Obj *CEError(Tcl_Interp *interp, const char *what, const char *s,
	Tcl_Size len);
static int CEIsName(const char *s, Tcl_Size len, int dots);
static int CEIsBinOp(const char *s, Tcl_Size len);
/*
 * v18n (5 décembre) : l'arbre canonique à plat. Le parcours des jetons de
 * l'analyseur d'expr (CTParse) applique les normalisations une seule fois
 * et remplit un bloc : des nœuds en préordre (comme les Tcl_Token :
 * chacun connaît le nombre de ses descendants) et un réservoir de texte.
 * La forme en listes (::tcl::expr::parse, l'extérieur) s'en déduit
 * (TclTypeCTToList) ; le graphe de forme et type map lisent le bloc directement,
 * sans un objet par nœud.
 *
 *     CT_LEAF   une feuille : son texte canonique
 *     CT_EMPTY  {} (les arguments d'une fonction sans argument)
 *     CT_BIN    {L op R} : le nœud, puis L, puis R
 *     CT_PRE    {{} op X} : le nœud, puis X (unaire, fonction, motif ())
 */

static CETree *
CTNew(void)
{
    CETree *ct = (CETree *) Tcl_Alloc(sizeof(CETree));

    memset(ct, 0, sizeof(CETree));
    ct->refCount = 1;
    ct->cap = 16;
    ct->node = (CTNode *) Tcl_Alloc(ct->cap * sizeof(CTNode));
    ct->pcap = 128;
    ct->pool = (char *) Tcl_Alloc(ct->pcap);
    return ct;
}

void
TclTypeCTRelease(CETree *ct)
{
    if (ct != NULL && --ct->refCount == 0) {
	Tcl_Free(ct->node);
	Tcl_Free(ct->pool);
	Tcl_Free(ct);
    }
}

static int
CTAdd(CETree *ct, int kind)
{
    if (ct->n == ct->cap) {
	ct->cap *= 2;
	ct->node = (CTNode *) Tcl_Realloc(ct->node, ct->cap * sizeof(CTNode));
    }
    ct->node[ct->n].kind = (unsigned char) kind;
    ct->node[ct->n].size = 0;
    ct->node[ct->n].off = ct->plen;
    ct->node[ct->n].len = 0;
    return ct->n++;
}

/* du texte au bout du réservoir */
static void
CTPool(void *cd, const char *s, Tcl_Size len)
{
    CETree *ct = (CETree *) cd;

    if (len < 0) {
	len = (Tcl_Size) strlen(s);
    }
    while (ct->plen + len > ct->pcap) {
	ct->pcap *= 2;
	ct->pool = (char *) Tcl_Realloc(ct->pool, ct->pcap);
    }
    memcpy(ct->pool + ct->plen, s, (size_t) len);
    ct->plen += (int) len;
}

/* le nœud i prend pour texte ce qui a été écrit depuis son début */
static void
CTClose(CETree *ct, int i)
{
    ct->node[i].len = ct->plen - ct->node[i].off;
}

static void
CTOp(CETree *ct, int i, const char *op, Tcl_Size len)
{
    ct->node[i].off = ct->plen;
    CTPool(ct, op, len);
    CTClose(ct, i);
}

/* le nœud i est-il une opération op (texte) ? */
int
TclTypeCTIsOp(const CETree *ct, int i, const char *op)
{
    size_t l = strlen(op);

    return (ct->node[i].kind == CT_BIN || ct->node[i].kind == CT_PRE)
	    && (size_t) ct->node[i].len == l
	    && memcmp(ct->pool + ct->node[i].off, op, l) == 0;
}

static int CTParse(Tcl_Interp *interp, CETree *ct, Tcl_Token *t, int bare,
	int depth);

/* la chaîne de « , » de n opérandes (CT_EMPTY s'il n'y en a pas) : les
 * n - 1 nœuds « , » d'abord (le plus extérieur en tête), puis les
 * opérandes dans l'ordre */
static int
CTChain(Tcl_Interp *interp, CETree *ct, Tcl_Token **ops, int n, int bare,
	int depth)
{
    int base, k;

    if (n == 0) {
	(void) CTAdd(ct, CT_EMPTY);
	return 1;
    }
    base = ct->n;
    for (k = 0; k < n - 1; k++) {
	CTOp(ct, CTAdd(ct, CT_BIN), ",", 1);
    }
    for (k = 0; k < n; k++) {
	if (!CTParse(interp, ct, ops[k], bare, depth + 1)) {
	    return 0;
	}
	if (k >= 1) {
	    /* (le nœud « , » qui finit avec l'opérande k : base + n - 1 - k) */
	    int j = base + n - 1 - k;

	    ct->node[j].size = ct->n - j - 1;
	}
    }
    return 1;
}

/* une valeur en littéral protégé, écrite par app (voir CELiteral) */
static void
CELiteralW(void (*app)(void *, const char *, Tcl_Size), void *cd,
	const char *v, Tcl_Size len)
{
    Tcl_Size k;
    int level = 0, braces = 1;

    for (k = 0; k < len && braces; k++) {
	if (v[k] == '\\') {
	    if (k + 1 >= len || v[k + 1] == '\n') {
		braces = 0;		/* \ final, ou \-fin de ligne */
	    }
	    k++;
	} else if (v[k] == '{') {
	    level++;
	} else if (v[k] == '}') {
	    if (level == 0) {
		braces = 0;
	    } else {
		level--;
	    }
	}
    }
    if (braces && level == 0) {
	app(cd, "{", 1);
	app(cd, v, len);
	app(cd, "}", 1);
	return;
    }
    app(cd, "\"", 1);
    for (k = 0; k < len; k++) {
	char c = v[k], b[8];

	switch (c) {
	case '\\': case '"': case '$': case '[': case ']':
	    b[0] = '\\';
	    b[1] = c;
	    app(cd, b, 2);
	    break;
	case '\n': app(cd, "\\n", 2); break;
	case '\t': app(cd, "\\t", 2); break;
	case '\r': app(cd, "\\r", 2); break;
	default:
	    if ((unsigned char) c < 0x20) {
		snprintf(b, sizeof(b), "\\x%02x", (unsigned char) c);
		app(cd, b, 4);
	    } else {
		app(cd, &c, 1);
	    }
	}
    }
    app(cd, "\"", 1);
}

static void
CEAppObj(void *cd, const char *s, Tcl_Size len)
{
    Tcl_AppendToObj((Tcl_Obj *) cd, s, len);
}

/* un nombre que Tcl lit (pas NaN) : son texte est gardé tel quel */
static int
CEIsNumber(const char *s, Tcl_Size len)
{
    void *ptr;
    int type, ok;
    char buf[64], *b = buf;

    /* (Tcl_GetNumber lit jusqu'au zéro final : une copie terminée) */
    if (len >= (Tcl_Size) sizeof(buf)) {
	b = (char *) Tcl_Alloc((size_t) len + 1);
    }
    memcpy(b, s, (size_t) len);
    b[len] = '\0';
    ok = Tcl_GetNumber(NULL, b, len, &ptr, &type) == TCL_OK
	    && type != TCL_NUMBER_NAN;
    if (b != buf) {
	Tcl_Free(b);
    }
    return ok;
}

/* le jeton SUB_EXPR t, dans le bloc (bare : un nom nu permis ici, la
 * gauche de « = » ou la droite de « is ») ; 0 et un message dans interp
 * (s'il y en a un) hors de la forme canonique */
static int
CTParse(Tcl_Interp *interp, CETree *ct, Tcl_Token *t, int bare, int depth)
{
    Tcl_Token *c = t + 1, *end = t + 1 + t->numComponents, *ops[256];
    int n, i;

    if (depth > 200) {
	(void) CEError(interp, "expression too deep", t->start, t->size);
	return 0;
    }
    if (t->type != TCL_TOKEN_SUB_EXPR || t->numComponents < 1) {
	(void) CEError(interp, "unexpected token", t->start, t->size);
	return 0;
    }
    if (c->type != TCL_TOKEN_OPERATOR) {
	/* une feuille */
	i = CTAdd(ct, CT_LEAF);
	if ((t->start[0] == '{' || t->start[0] == '"')
		&& t->numComponents == 1 && c->type == TCL_TOKEN_TEXT) {
	    CELiteralW(CTPool, ct, c->start, c->size);
	} else if (t->start[0] == '"') {
	    /* une chaîne avec des substitutions : telle qu'écrite */
	    CTPool(ct, t->start, t->size);
	} else if (c->type == TCL_TOKEN_TEXT && t->numComponents == 1) {
	    if (CEIsNumber(c->start, c->size)) {
		CTPool(ct, c->start, c->size);
	    } else if (bare && CEIsName(c->start, c->size, 1)) {
		CTPool(ct, c->start, c->size);
	    } else {
		CELiteralW(CTPool, ct, c->start, c->size);	/* true, un
								 * mot */
	    }
	} else if (c->type == TCL_TOKEN_VARIABLE
		&& (int) t->numComponents == (int) c->numComponents + 1) {
	    int simple = (c->numComponents == 1
		    || (c->numComponents == 2 && c[2].type == TCL_TOKEN_TEXT));
	    Tcl_Size k2;

	    for (k2 = 0; simple && k2 < c[1].size; k2++) {
		simple = c[1].start[k2] != '}' && c[1].start[k2] != '{';
	    }
	    for (k2 = 0; simple && c->numComponents == 2 && k2 < c[2].size;
		    k2++) {
		simple = c[2].start[k2] != '}' && c[2].start[k2] != '{'
			&& c[2].start[k2] != '\\';
	    }
	    if (simple && c[1].type == TCL_TOKEN_TEXT) {
		CTPool(ct, "${", 2);
		CTPool(ct, c[1].start, c[1].size);
		if (c->numComponents == 2) {
		    CTPool(ct, "(", 1);
		    CTPool(ct, c[2].start, c[2].size);
		    CTPool(ct, ")", 1);
		}
		CTPool(ct, "}", 1);
	    } else {
		/* un indice calculé : la variable entre guillemets, telle
		 * qu'écrite (la même lecture) */
		CTPool(ct, "\"", 1);
		for (k2 = 0; k2 < t->size; k2++) {
		    if (t->start[k2] == '"') {
			CTPool(ct, "\\", 1);
		    }
		    CTPool(ct, t->start + k2, 1);
		}
		CTPool(ct, "\"", 1);
	    }
	} else if ((c->type == TCL_TOKEN_COMMAND
		|| (c->type == TCL_TOKEN_SUB_EXPR && c->numComponents == 0))
		&& t->numComponents == 1) {
	    /* [cmd], [( E )] : "[cmd]" */
	    CTPool(ct, "\"", 1);
	    CTPool(ct, c->start, c->size);
	    CTPool(ct, "\"", 1);
	} else {
	    (void) CEError(interp, "cannot write this operand canonically",
		    t->start, t->size);
	    return 0;
	}
	CTClose(ct, i);
	return 1;
    }
    n = TclTypeSHOperands(c, end, ops, 256);
    if (n < 0) {
	(void) CEError(interp, "unexpected tokens", t->start, t->size);
	return 0;
    }
    if (c->size == 1 && c->start[0] == '(') {
	/* (un motif d'affectation : ses noms nus) */
	i = CTAdd(ct, CT_PRE);
	CTOp(ct, i, "()", 2);
	if (!CTChain(interp, ct, ops, n, bare, depth)) {
	    return 0;
	}
	ct->node[i].size = ct->n - i - 1;
	return 1;
    }
    if (c->size == 1 && c->start[0] == '?' && n == 3) {
	int q = CTAdd(ct, CT_BIN), col;

	CTOp(ct, q, "?", 1);
	if (!CTParse(interp, ct, ops[0], 0, depth + 1)) {
	    return 0;
	}
	col = CTAdd(ct, CT_BIN);
	CTOp(ct, col, ":", 1);
	if (!CTParse(interp, ct, ops[1], 0, depth + 1)
		|| !CTParse(interp, ct, ops[2], 0, depth + 1)) {
	    return 0;
	}
	ct->node[col].size = ct->n - col - 1;
	ct->node[q].size = ct->n - q - 1;
	return 1;
    }
    if (n == 2 && CEIsBinOp(c->start, c->size)) {
	int isAssign = (c->size == 1 && c->start[0] == '=');
	int isIs = (c->size == 2 && memcmp(c->start, "is", 2) == 0);

	i = CTAdd(ct, CT_BIN);
	CTOp(ct, i, c->start, c->size);
	if (!CTParse(interp, ct, ops[0], isAssign || isIs, depth + 1)
		|| !CTParse(interp, ct, ops[1], isIs, depth + 1)) {
	    return 0;
	}
	ct->node[i].size = ct->n - i - 1;
	return 1;
    }
    if (n == 1 && c->size == 1 && strchr("-+!~", c->start[0]) != NULL) {
	i = CTAdd(ct, CT_PRE);
	CTOp(ct, i, c->start, 1);
	if (!CTParse(interp, ct, ops[0], 0, depth + 1)) {
	    return 0;
	}
	ct->node[i].size = ct->n - i - 1;
	return 1;
    }
    if (CEIsName(c->start, c->size, 0)) {
	/* une fonction (le nom de l'opérateur), ses arguments */
	i = CTAdd(ct, CT_PRE);
	CTOp(ct, i, c->start, c->size);
	if (!CTChain(interp, ct, ops, n, 0, depth)) {
	    return 0;
	}
	ct->node[i].size = ct->n - i - 1;
	return 1;
    }
    (void) CEError(interp, "cannot write this operator canonically",
	    t->start, t->size);
    return 0;
}

/* le bloc d'une expression déjà analysée (son premier jeton), ou NULL */
CETree *
TclTypeCTOfTokens(Tcl_Interp *interp, Tcl_Token *t)
{
    CETree *ct = CTNew();

    if (!CTParse(interp, ct, t, 0, 0)) {
	TclTypeCTRelease(ct);
	return NULL;
    }
    return ct;
}

/* le bloc du texte d'une expression, ou NULL (sans message : interp n'est
 * qu'une aide à l'analyse) */
CETree *
TclTypeCTOfText(Tcl_Interp *interp, const char *s, Tcl_Size len)
{
    Tcl_Parse parse;
    CETree *ct = NULL;

    (void) interp;
    if (Tcl_ParseExpr(NULL, s, len, &parse) != TCL_OK) {
	return NULL;
    }
    if (parse.numTokens > 0) {
	ct = TclTypeCTOfTokens(NULL, parse.tokenPtr);
    }
    Tcl_FreeParse(&parse);
    return ct;
}

/* la forme en listes du sous-arbre i (l'extérieur ; les diagnostics) */
Tcl_Obj *
TclTypeCTToList(const CETree *ct, int i)
{
    const CTNode *nd = &ct->node[i];
    Tcl_Obj *e[3];

    switch (nd->kind) {
    case CT_LEAF:
	return Tcl_NewStringObj(ct->pool + nd->off, nd->len);
    case CT_EMPTY:
	return Tcl_NewObj();
    case CT_BIN:
	e[0] = TclTypeCTToList(ct, i + 1);
	e[1] = Tcl_NewStringObj(ct->pool + nd->off, nd->len);
	e[2] = TclTypeCTToList(ct, CT_NEXT(ct, i + 1));
	return Tcl_NewListObj(3, e);
    default:
	e[0] = Tcl_NewObj();
	e[1] = Tcl_NewStringObj(ct->pool + nd->off, nd->len);
	e[2] = TclTypeCTToList(ct, i + 1);
	return Tcl_NewListObj(3, e);
    }
}

static Tcl_Obj *CENumber(const char *s, Tcl_Size len);
/*
 * v18m : les expressions canoniques (document « Canonical expressions »,
 * novembre 2026). ::tcl::expr::parse EXPR rend l'arbre de triplets d'une
 * expression, lu par l'analyseur d'expr lui-même (les jetons de
 * Tcl_ParseExpr) ; ::tcl::expr::format ARBRE en écrit la forme canonique,
 * entièrement parenthésée, chaque feuille protégée. Garantie : évaluée par
 * expr, la forme canonique donne exactement l'arbre dont elle vient ; et
 * parse [format $t] rend $t.
 *
 * L'arbre : {} (rien : la gauche d'un unaire, les arguments de rand()) ;
 * une feuille {${a}}, {{x y}}, {16}, {"[cmd]"} (sa forme canonique) ; un
 * nœud {L op R}. Unaire {{} - X} ; appel {{} max ARGS} ; liste (TIP 759)
 * {{} () ELEMENTS} ; arguments et éléments en chaîne de « , » ; ternaire
 * {C ? {A : B}}.
 */

static const char *const ceBinOps[] = {
    "+", "-", "*", "/", "%", "**", "==", "!=", "<", ">", "<=", ">=",
    "eq", "ne", "lt", "gt", "le", "ge", "in", "ni", "&&", "||", "&", "|",
    "^", "<<", ">>", "=", ";", ",", "is", ":", NULL
};

static int
CEIsBinOp(const char *s, Tcl_Size len)
{
    int k;

    for (k = 0; ceBinOps[k]; k++) {
	if ((Tcl_Size) strlen(ceBinOps[k]) == len
		&& memcmp(ceBinOps[k], s, (size_t) len) == 0) {
	    return 1;
	}
    }
    return 0;
}

static int
CEIsName(const char *s, Tcl_Size len, int dots)
{
    Tcl_Size k;

    if (len == 0 || !(isalpha(UCHAR(s[0])) || s[0] == '_' || s[0] == ':')) {
	return 0;
    }
    for (k = 0; k < len; k++) {
	if (!(isalnum(UCHAR(s[k])) || s[k] == '_' || s[k] == ':'
		|| (dots && (s[k] == '.' || s[k] == '/')))) {
	    return 0;
	}
    }
    return 1;
}

/* une valeur en littéral protégé : {valeur} si les accolades la gardent
 * telle quelle, sinon "valeur" avec ses caractères spéciaux échappés */
static void CELiteralW(void (*app)(void *, const char *, Tcl_Size),
	void *cd, const char *v, Tcl_Size len);
static void CEAppObj(void *cd, const char *s, Tcl_Size len);

static void
CELiteral(Tcl_Obj *out, const char *v, Tcl_Size len)
{
    CELiteralW(CEAppObj, out, v, len);
}

/* un nombre écrit tel quel (son texte fait partie de la valeur : eq, ni,
 * une liste le montrent ; 0x10 n'est pas 16 pour eq), ou NULL */
static Tcl_Obj *
CENumber(const char *s, Tcl_Size len)
{
    Tcl_Obj *o = Tcl_NewStringObj(s, len);
    void *ptr;
    int type;

    Tcl_IncrRefCount(o);
    if (Tcl_GetNumberFromObj(NULL, o, &ptr, &type) != TCL_OK
	    || (type == TCL_NUMBER_NAN)) {
	Tcl_DecrRefCount(o);
	return NULL;
    }
    /* (une copie sans représentation interne : le texte seul) */
    {
	Tcl_Obj *r = Tcl_NewStringObj(s, len);

	Tcl_DecrRefCount(o);
	return r;
    }
}

static int CEFormatArgs(Tcl_Interp *interp, Tcl_Obj *t, Tcl_Obj *out,
	int bare, int depth);

static Tcl_Obj *
CEError(Tcl_Interp *interp, const char *what, const char *s, Tcl_Size len)
{
    if (interp == NULL) {
	return NULL;			/* (type map : sans message) */
    }
    Tcl_SetObjResult(interp, Tcl_ObjPrintf("%s: \"%.*s\"", what, (int) len,
	    s));
    Tcl_SetErrorCode(interp, "TCL", "EXPR", "CANONICAL", (char *) NULL);
    return NULL;
}

/* l'arbre du jeton SUB_EXPR t, en listes (v18n : par le bloc à plat) */
Tcl_Obj *
TclTypeCEParseTok(Tcl_Interp *interp, Tcl_Token *t, int bare, int depth)
{
    CETree *ct = CTNew();
    Tcl_Obj *r = NULL;

    if (CTParse(interp, ct, t, bare, depth)) {
	r = TclTypeCTToList(ct, 0);
    }
    TclTypeCTRelease(ct);
    return r;
}

int
TclTypeExprParseObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Parse parse;
    Tcl_Size len;
    const char *s;
    Tcl_Obj *r;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "expression");
	return TCL_ERROR;
    }
    s = Tcl_GetStringFromObj(objv[1], &len);
    if (Tcl_ParseExpr(interp, s, len, &parse) != TCL_OK) {
	return TCL_ERROR;
    }
    if (parse.numTokens == 0) {
	Tcl_FreeParse(&parse);
	(void) CEError(interp, "empty expression", s, len);
	return TCL_ERROR;
    }
    r = TclTypeCEParseTok(interp, parse.tokenPtr, 0, 0);
    Tcl_FreeParse(&parse);
    if (r == NULL) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, r);
    return TCL_OK;
}

/* une feuille de l'arbre : une seule opérande, sous une forme protégée */
static int
CELeafOk(Tcl_Interp *interp, const char *s, Tcl_Size len, int bare)
{
    Tcl_Parse parse;
    const char *end = s + len;
    int ok = 0;
    Tcl_Obj *num;

    if (len == 0) {
	return 0;
    }
    if (s[0] == '$' && len > 3 && s[1] == '{') {
	if (Tcl_ParseVarName(NULL, s, len, &parse, 0) == TCL_OK) {
	    ok = parse.numTokens > 0
		    && parse.tokenPtr[0].type == TCL_TOKEN_VARIABLE
		    && parse.tokenPtr[0].start + parse.tokenPtr[0].size == end;
	    Tcl_FreeParse(&parse);
	}
	return ok;
    }
    if (s[0] == '{') {
	const char *term;

	if (Tcl_ParseBraces(NULL, s, len, &parse, 0, &term) == TCL_OK) {
	    ok = (term == end);
	    Tcl_FreeParse(&parse);
	}
	return ok;
    }
    if (s[0] == '"') {
	const char *term;

	if (Tcl_ParseQuotedString(interp, s, len, &parse, 0, &term)
		== TCL_OK) {
	    ok = (term == end);
	    Tcl_FreeParse(&parse);
	}
	Tcl_ResetResult(interp);
	return ok;
    }
    if ((num = CENumber(s, len)) != NULL) {
	Tcl_DecrRefCount(Tcl_NewListObj(1, &num));
	return 1;
    }
    (void) interp;
    return bare && CEIsName(s, len, 1);
}

int
TclTypeCEFormat(Tcl_Interp *interp, Tcl_Obj *t, Tcl_Obj *out, int bare, int depth)
{
    Tcl_Obj **ev;
    Tcl_Size n, ol;
    const char *op;

    if (depth > 200 || Tcl_ListObjGetElements(interp, t, &n, &ev)
	    != TCL_OK) {
	if (depth > 200) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj("tree too deep", -1));
	}
	return TCL_ERROR;
    }
    if (n == 0) {
	return TCL_OK;			/* rien */
    }
    if (n == 1) {
	Tcl_Size ll;
	const char *l = Tcl_GetStringFromObj(t, &ll);

	while (ll > 0 && isspace(UCHAR(*l))) {	/* (le texte, sans blancs) */
	    l++;
	    ll--;
	}
	while (ll > 0 && isspace(UCHAR(l[ll - 1]))) {
	    ll--;
	}

	if (!CELeafOk(interp, l, ll, bare)) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "leaf \"%s\" is not a canonical operand", l));
	    Tcl_SetErrorCode(interp, "TCL", "EXPR", "CANONICAL", (char *) NULL);
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, l, ll);
	return TCL_OK;
    }
    if (n != 3) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"value \"%s\" matches no variant of exprtree", Tcl_GetString(t)));
	Tcl_SetErrorCode(interp, "TCL", "EXPR", "CANONICAL", (char *) NULL);
	return TCL_ERROR;
    }
    op = Tcl_GetStringFromObj(ev[1], &ol);
    if (Tcl_ListObjLength(NULL, ev[0], &n) == TCL_OK && n == 0) {
	/* unaire, appel, liste */
	if (ol == 2 && strcmp(op, "()") == 0) {
	    Tcl_AppendToObj(out, "(", 1);
	    if (CEFormatArgs(interp, ev[2], out, bare, depth) != TCL_OK) {
		return TCL_ERROR;
	    }
	    Tcl_AppendToObj(out, ")", 1);
	    return TCL_OK;
	}
	if (ol == 1 && strchr("-+!~", op[0]) != NULL) {
	    Tcl_AppendPrintfToObj(out, "(%s ", op);
	    if (TclTypeCEFormat(interp, ev[2], out, 0, depth + 1) != TCL_OK) {
		return TCL_ERROR;
	    }
	    Tcl_AppendToObj(out, ")", 1);
	    return TCL_OK;
	}
	if (CEIsName(op, ol, 0)) {
	    Tcl_AppendPrintfToObj(out, "%s(", op);
	    if (CEFormatArgs(interp, ev[2], out, 0, depth) != TCL_OK) {
		return TCL_ERROR;
	    }
	    Tcl_AppendToObj(out, ")", 1);
	    return TCL_OK;
	}
    } else if (ol == 1 && op[0] == '?') {
	Tcl_Obj **bv;
	Tcl_Size bn;

	if (Tcl_ListObjGetElements(interp, ev[2], &bn, &bv) != TCL_OK
		|| bn != 3 || strcmp(Tcl_GetString(bv[1]), ":") != 0) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "the right of \"?\" must be {A : B}", -1));
	    Tcl_SetErrorCode(interp, "TCL", "EXPR", "CANONICAL", (char *) NULL);
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, "(", 1);
	if (TclTypeCEFormat(interp, ev[0], out, 0, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, " ? ", 3);
	if (TclTypeCEFormat(interp, bv[0], out, 0, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, " : ", 3);
	if (TclTypeCEFormat(interp, bv[2], out, 0, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, ")", 1);
	return TCL_OK;
    } else if (CEIsBinOp(op, ol) && strcmp(op, ",") != 0
	    && strcmp(op, ":") != 0) {
	Tcl_AppendToObj(out, "(", 1);
	if (TclTypeCEFormat(interp, ev[0], out, strcmp(op, "=") == 0
		|| strcmp(op, "is") == 0, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendPrintfToObj(out, " %s ", op);
	if (TclTypeCEFormat(interp, ev[2], out, strcmp(op, "is") == 0, depth + 1)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, ")", 1);
	return TCL_OK;
    }
    Tcl_SetObjResult(interp, Tcl_ObjPrintf("unknown operator \"%s\"", op));
    Tcl_SetErrorCode(interp, "TCL", "EXPR", "CANONICAL", (char *) NULL);
    return TCL_ERROR;
}

/* les arguments (ou éléments) : la chaîne de « , », séparés par ", " */
static int
CEFormatArgs(Tcl_Interp *interp, Tcl_Obj *t, Tcl_Obj *out, int bare,
	int depth)
{
    Tcl_Obj **ev;
    Tcl_Size n;

    if (Tcl_ListObjGetElements(interp, t, &n, &ev) != TCL_OK) {
	return TCL_ERROR;
    }
    if (n == 3 && strcmp(Tcl_GetString(ev[1]), ",") == 0) {
	if (CEFormatArgs(interp, ev[0], out, bare, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, ", ", 2);
	return TclTypeCEFormat(interp, ev[2], out, bare, depth + 1);
    }
    return TclTypeCEFormat(interp, t, out, bare, depth + 1);
}

/* ::tcl::expr::literal VALEUR : la feuille d'une valeur, protégée
 * ({valeur}, ou "…" échappé) : jamais relue comme du code */
int
TclTypeExprLiteralObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *out;
    Tcl_Size len;
    const char *v;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "value");
	return TCL_ERROR;
    }
    v = Tcl_GetStringFromObj(objv[1], &len);
    out = Tcl_NewObj();
    CELiteral(out, v, len);
    Tcl_SetObjResult(interp, out);
    return TCL_OK;
}

int
TclTypeExprFormatObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *out;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "tree");
	return TCL_ERROR;
    }
    out = Tcl_NewObj();
    Tcl_IncrRefCount(out);
    if (TclTypeCEFormat(interp, objv[1], out, 0, 0) != TCL_OK) {
	Tcl_DecrRefCount(out);
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, out);
    Tcl_DecrRefCount(out);
    return TCL_OK;
}

/*
 * 13 décembre : le type réservé expr (TIP 1, note § 6 quater). Une
 * expression rangée en arbre étiqueté, que les chemins et les sauts
 * parcourent : chaque nœud est une liste dont le premier élément dit la
 * sorte (le champ kind), ce qui rend la somme disjointe (une chaîne seule ne
 * dirait pas une feuille d'un nœud).
 *     n     {n GAUCHE OP DROITE}       un opérateur binaire
 *     pre   {pre OP DROITE}            un unaire (-, !, ~)
 *     call  {call FN {ARGS…}}          une fonction, ses arguments en liste
 *     tuple {tuple {ÉLÉMENTS…}}        (a,b) de la TIP 759
 *     seq   {seq {INSTRUCTIONS…}}      a = 4; b = 5; …
 *     var   {var NOM}                  $a, $T(x)
 *     word  {word TEXTE}               un mot nu (la cible de a = …)
 *     lit   {lit VALEUR}               4, {abc}, "a\nb"
 *     str   {str TEXTE}                "x$a" (substitutions gardées)
 *     cmd   {cmd SCRIPT}               [llength $L]
 *     sub   {sub ARBRE}                [( … )], une expression imbriquée
 * Les chaînes de « , » et de « ; » de l'arbre canonique (binaires) y sont
 * à plat. La chaîne d'une valeur expr est son texte source (TclExprTreeText).
 */

static Tcl_Obj *
ETPair(const char *kind, Tcl_Obj *a)
{
    Tcl_Obj *e[2];

    e[0] = Tcl_NewStringObj(kind, -1);
    e[1] = a;
    return Tcl_NewListObj(2, e);
}

static Tcl_Obj *ETOfCT(const CETree *ct, int i);

/* une chaîne de « op » (« , » ou « ; ») mise à plat dans list */
static void
ETFlatten(const CETree *ct, int i, const char *op, Tcl_Obj *list)
{
    if (ct->node[i].kind == CT_EMPTY) {
	return;
    }
    if (ct->node[i].kind == CT_BIN && TclTypeCTIsOp(ct, i, op)) {
	ETFlatten(ct, CT_L(ct, i), op, list);
	ETFlatten(ct, CT_R(ct, i), op, list);
	return;
    }
    Tcl_ListObjAppendElement(NULL, list, ETOfCT(ct, i));
}

/* une feuille, d'après sa forme canonique */
static Tcl_Obj *
ETLeaf(const char *s, Tcl_Size len)
{
    if (len >= 3 && s[0] == '$' && s[1] == '{' && s[len - 1] == '}') {
	return ETPair("var", Tcl_NewStringObj(s + 2, len - 3));
    }
    if (len >= 2 && s[0] == '{') {
	Tcl_Obj *o = Tcl_NewStringObj(s, len), *e = NULL, *r;

	Tcl_IncrRefCount(o);
	if (Tcl_ListObjIndex(NULL, o, 0, &e) == TCL_OK && e != NULL) {
	    r = ETPair("lit", Tcl_DuplicateObj(e));
	} else {
	    r = ETPair("lit", Tcl_NewStringObj(s, len));
	}
	Tcl_DecrRefCount(o);
	return r;
    }
    if (len >= 2 && s[0] == '"') {
	Tcl_Parse p;
	const char *end;
	Tcl_Obj *r = NULL;

	if (Tcl_ParseQuotedString(NULL, s, len, &p, 0, &end) == TCL_OK) {
	    int k, plain = 1;
	    Tcl_Token *t = p.tokenPtr;

	    for (k = 0; k < p.numTokens; k++) {
		if (t[k].type != TCL_TOKEN_TEXT && t[k].type != TCL_TOKEN_BS) {
		    plain = 0;
		}
	    }
	    if (plain) {
		/* un littéral écrit entre guillemets : sa valeur */
		Tcl_Obj *v = Tcl_NewObj();

		for (k = 0; k < p.numTokens; k++) {
		    if (t[k].type == TCL_TOKEN_BS) {
			char buf[8];
			Tcl_Size n = Tcl_UtfBackslash(t[k].start, NULL, buf);

			Tcl_AppendToObj(v, buf, n);
		    } else {
			Tcl_AppendToObj(v, t[k].start, t[k].size);
		    }
		}
		r = ETPair("lit", v);
	    } else if ((t[0].type == TCL_TOKEN_COMMAND
		    || t[0].type == TCL_TOKEN_SUB_EXPR)
		    && t[0].start == s + 1 && t[0].size == len - 2) {
		/* [script] seul ; [( … )] : une expression imbriquée */
		const char *b = t[0].start + 1;
		Tcl_Size bl = t[0].size - 2, a = 0, z = bl;

		while (a < z && isspace(UCHAR(b[a]))) {
		    a++;
		}
		while (z > a && isspace(UCHAR(b[z - 1]))) {
		    z--;
		}
		if (z - a >= 2 && b[a] == '(' && b[z - 1] == ')') {
		    CETree *in = TclTypeCTOfText(NULL, b + a + 1, z - a - 2);

		    if (in != NULL) {
			r = ETPair("sub", ETOfCT(in, 0));
			TclTypeCTRelease(in);
		    }
		}
		if (r == NULL) {
		    /* une commande seule : ses mots source ; plusieurs
		     * commandes ([a; b]) : une chaîne à substitution */
		    Tcl_Obj *w = TclWordsOfText(NULL, b, bl);

		    if (w != NULL) {
			r = ETPair("cmd", w);
		    }
		}
	    }
	    Tcl_FreeParse(&p);
	}
	if (r == NULL) {
	    r = ETPair("str", Tcl_NewStringObj(s + 1, len - 2));
	}
	return r;
    }
    if (CEIsName(s, len, 0) && CENumber(s, len) == NULL) {
	return ETPair("word", Tcl_NewStringObj(s, len));
    }
    return ETPair("lit", Tcl_NewStringObj(s, len));	/* un nombre */
}

static Tcl_Obj *
ETOfCT(const CETree *ct, int i)
{
    const CTNode *nd = &ct->node[i];
    Tcl_Obj *e[4];

    switch (nd->kind) {
    case CT_LEAF:
	return ETLeaf(CT_TEXT(ct, i), nd->len);
    case CT_EMPTY:
	return ETPair("lit", Tcl_NewObj());
    case CT_BIN:
	if (TclTypeCTIsOp(ct, i, ";")) {
	    Tcl_Obj *l = Tcl_NewObj();

	    ETFlatten(ct, i, ";", l);
	    return ETPair("seq", l);
	}
	e[0] = Tcl_NewStringObj("n", 1);
	e[1] = ETOfCT(ct, CT_L(ct, i));
	e[2] = Tcl_NewStringObj(CT_TEXT(ct, i), nd->len);
	e[3] = ETOfCT(ct, CT_R(ct, i));
	return Tcl_NewListObj(4, e);
    default: {			/* CT_PRE */
	const char *op = CT_TEXT(ct, i);

	if (nd->len == 2 && op[0] == '(' && op[1] == ')') {
	    Tcl_Obj *l = Tcl_NewObj();

	    ETFlatten(ct, CT_X(ct, i), ",", l);
	    return ETPair("tuple", l);
	}
	if (CEIsName(op, nd->len, 0)) {
	    Tcl_Obj *l = Tcl_NewObj();

	    ETFlatten(ct, CT_X(ct, i), ",", l);
	    e[0] = Tcl_NewStringObj("call", 4);
	    e[1] = Tcl_NewStringObj(op, nd->len);
	    e[2] = l;
	    return Tcl_NewListObj(3, e);
	}
	e[0] = Tcl_NewStringObj("pre", 3);
	e[1] = Tcl_NewStringObj(op, nd->len);
	e[2] = ETOfCT(ct, CT_X(ct, i));
	return Tcl_NewListObj(3, e);
    }
    }
}

/* l'arbre étiqueté d'un texte d'expression, ou NULL (message si interp) */
Tcl_Obj *
TclExprTreeOfText(Tcl_Interp *interp, const char *s, Tcl_Size len)
{
    CETree *ct = TclTypeCTOfText(NULL, s, len);
    Tcl_Obj *r;

    if (ct == NULL || ct->n == 0) {
	if (ct != NULL) {
	    TclTypeCTRelease(ct);
	}
	if (interp != NULL) {
	    Tcl_Parse p;

	    if (Tcl_ParseExpr(interp, s, len, &p) == TCL_OK) {
		Tcl_FreeParse(&p);
		(void) CEError(interp, "not an expression", s, len);
	    }
	}
	return NULL;
    }
    r = ETOfCT(ct, 0);
    TclTypeCTRelease(ct);
    return r;
}

/* ---- le texte source d'un arbre ---- */

static int
ETPrec(const char *op, int *rightAssoc)
{
    static const struct { const char *op; int p; } t[] = {
	{"**", 13}, {"*", 11}, {"/", 11}, {"%", 11}, {"+", 10}, {"-", 10},
	{"<<", 9}, {">>", 9}, {"<", 8}, {">", 8}, {"<=", 8}, {">=", 8},
	{"lt", 8}, {"gt", 8}, {"le", 8}, {"ge", 8}, {"in", 7}, {"ni", 7},
	{"==", 6}, {"!=", 6}, {"eq", 6}, {"ne", 6}, {"&", 5}, {"^", 4},
	{"|", 3}, {"&&", 2}, {"||", 1}, {"?", 0}, {"=", -1}, {NULL, 0}
    };
    int k;

    *rightAssoc = (strcmp(op, "**") == 0 || strcmp(op, "=") == 0
	    || strcmp(op, "?") == 0);
    for (k = 0; t[k].op; k++) {
	if (strcmp(t[k].op, op) == 0) {
	    return t[k].p;
	}
    }
    return -100;			/* inconnu : entre parenthèses */
}

/* le contenu d'un nœud (une valeur typée : son contenu) */
static Tcl_Obj *
ETContent(Tcl_Obj *o)
{
    Tcl_Obj *c = NULL;

    if (TclAnnotInfo(o, &c, NULL, NULL, NULL) == 1 && c != NULL) {
	return c;
    }
    return o;
}

static void ETText(Tcl_Obj *node, Tcl_DString *ds, int depth);

static void
ETDsApp(void *cd, const char *s, Tcl_Size len)
{
    Tcl_DStringAppend((Tcl_DString *) cd, s, len);
}

/* le fils, entre parenthèses si sa priorité l'exige */
static void
ETChild(Tcl_Obj *child, int parentPrec, int side, int rightAssoc,
	Tcl_DString *ds, int depth)
{
    Tcl_Obj **v, *c = ETContent(child);
    Tcl_Size n;
    int paren = 0, ra;

    if (Tcl_ListObjGetElements(NULL, c, &n, &v) == TCL_OK && n >= 1) {
	const char *k = Tcl_GetString(v[0]);

	if (strcmp(k, "n") == 0 && n == 4) {
	    int p = ETPrec(Tcl_GetString(v[2]), &ra);

	    paren = (p == -100 || parentPrec == -100 || p < parentPrec
		    || (p == parentPrec && (rightAssoc ? side == 0 : side == 1)));
	} else if (strcmp(k, "pre") == 0) {
	    paren = (parentPrec >= 13);
	} else if (strcmp(k, "seq") == 0) {
	    paren = 1;
	}
    }
    if (paren) {
	Tcl_DStringAppend(ds, "(", 1);
    }
    ETText(child, ds, depth + 1);
    if (paren) {
	Tcl_DStringAppend(ds, ")", 1);
    }
}

static void
ETList(Tcl_Obj *l, const char *sep, Tcl_DString *ds, int depth)
{
    Tcl_Obj **v;
    Tcl_Size n, k;

    if (Tcl_ListObjGetElements(NULL, ETContent(l), &n, &v) != TCL_OK) {
	Tcl_DStringAppend(ds, Tcl_GetString(l), -1);
	return;
    }
    for (k = 0; k < n; k++) {
	if (k > 0) {
	    Tcl_DStringAppend(ds, sep, -1);
	}
	ETChild(v[k], -50, 0, 0, ds, depth);
    }
}

static void
ETText(Tcl_Obj *node, Tcl_DString *ds, int depth)
{
    Tcl_Obj **v, *c = ETContent(node);
    Tcl_Size n, len;
    const char *k, *s;

    if (depth > 1000 || Tcl_ListObjGetElements(NULL, c, &n, &v) != TCL_OK
	    || n < 2) {
	Tcl_DStringAppend(ds, Tcl_GetString(c), -1);
	return;
    }
    k = Tcl_GetString(v[0]);
    if (strcmp(k, "n") == 0 && n == 4) {
	const char *op = Tcl_GetString(v[2]);
	int ra, p = ETPrec(op, &ra);

	if (strcmp(op, "?") == 0) {
	    /* C ? A : B : la droite est le nœud « : », sans parenthèses */
	    Tcl_Obj **w;
	    Tcl_Size m;

	    ETChild(v[1], 0, 0, 1, ds, depth);
	    Tcl_DStringAppend(ds, " ? ", 3);
	    if (Tcl_ListObjGetElements(NULL, ETContent(v[3]), &m, &w) == TCL_OK
		    && m == 4 && strcmp(Tcl_GetString(w[0]), "n") == 0
		    && strcmp(Tcl_GetString(w[2]), ":") == 0) {
		ETChild(w[1], 0, 0, 1, ds, depth);
		Tcl_DStringAppend(ds, " : ", 3);
		ETChild(w[3], 0, 1, 1, ds, depth);
	    } else {
		ETChild(v[3], 0, 1, 1, ds, depth);
	    }
	    return;
	}
	ETChild(v[1], p, 0, ra, ds, depth);
	Tcl_DStringAppend(ds, " ", 1);
	Tcl_DStringAppend(ds, op, -1);
	Tcl_DStringAppend(ds, " ", 1);
	ETChild(v[3], p, 1, ra, ds, depth);
    } else if (strcmp(k, "pre") == 0 && n == 3) {
	Tcl_DStringAppend(ds, Tcl_GetString(v[1]), -1);
	ETChild(v[2], 12, 1, 0, ds, depth);
    } else if (strcmp(k, "call") == 0 && n == 3) {
	Tcl_DStringAppend(ds, Tcl_GetString(v[1]), -1);
	Tcl_DStringAppend(ds, "(", 1);
	ETList(v[2], ", ", ds, depth);
	Tcl_DStringAppend(ds, ")", 1);
    } else if (strcmp(k, "tuple") == 0) {
	Tcl_DStringAppend(ds, "(", 1);
	ETList(v[1], ", ", ds, depth);
	Tcl_DStringAppend(ds, ")", 1);
    } else if (strcmp(k, "seq") == 0) {
	ETList(v[1], "; ", ds, depth);
    } else if (strcmp(k, "var") == 0) {
	s = Tcl_GetStringFromObj(v[1], &len);
	if (CEIsName(s, len, 0)) {
	    Tcl_DStringAppend(ds, "$", 1);
	    Tcl_DStringAppend(ds, s, len);
	} else {
	    Tcl_DStringAppend(ds, "${", 2);
	    Tcl_DStringAppend(ds, s, len);
	    Tcl_DStringAppend(ds, "}", 1);
	}
    } else if (strcmp(k, "word") == 0) {
	Tcl_DStringAppend(ds, Tcl_GetString(v[1]), -1);
    } else if (strcmp(k, "lit") == 0) {
	Tcl_Obj *num;

	s = Tcl_GetStringFromObj(v[1], &len);
	if (len > 0 && (num = CENumber(s, len)) != NULL) {
	    TclDiscard(num);
	    Tcl_DStringAppend(ds, s, len);
	} else {
	    CELiteralW(ETDsApp, ds, s, len);
	}
    } else if (strcmp(k, "str") == 0) {
	Tcl_DStringAppend(ds, "\"", 1);
	Tcl_DStringAppend(ds, Tcl_GetString(v[1]), -1);
	Tcl_DStringAppend(ds, "\"", 1);
    } else if (strcmp(k, "cmd") == 0) {
	Tcl_Obj *w = TclWordsText(v[1]);

	Tcl_IncrRefCount(w);
	Tcl_DStringAppend(ds, "[", 1);
	Tcl_DStringAppend(ds, Tcl_GetString(w), -1);
	Tcl_DStringAppend(ds, "]", 1);
	Tcl_DecrRefCount(w);
    } else if (strcmp(k, "sub") == 0) {
	Tcl_DStringAppend(ds, "[(", 2);
	ETText(v[1], ds, depth + 1);
	Tcl_DStringAppend(ds, ")]", 2);
    } else {
	Tcl_DStringAppend(ds, Tcl_GetString(c), -1);
    }
}

/* le texte source d'un arbre expr (une référence à zéro) */
Tcl_Obj *
TclExprTreeText(Tcl_Obj *tree)
{
    Tcl_DString ds;
    Tcl_Obj *r;

    Tcl_DStringInit(&ds);
    ETText(tree, &ds, 0);
    r = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    return r;
}

/* ::tcl::expr::tree TEXTE : l'arbre étiqueté ; ::tcl::expr::source ARBRE */
int
TclExprTreeObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Size len;
    const char *s;
    Tcl_Obj *r;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "expression");
	return TCL_ERROR;
    }
    s = Tcl_GetStringFromObj(ETContent(objv[1]), &len);
    if (TclIsAnnotated(objv[1]) && (TclTypedIsExpr(objv[1])
	    || TclTypedCommandKind(objv[1]) == 'e')) {
	Tcl_SetObjResult(interp, Tcl_DuplicateObj(ETContent(objv[1])));
	return TCL_OK;
    }
    r = TclExprTreeOfText(interp, s, len);
    if (r == NULL) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, r);
    return TCL_OK;
}

int
TclExprSourceObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "tree");
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, TclExprTreeText(objv[1]));
    return TCL_OK;
}

/* ---- la mise en forme d'une valeur : un texte source devient un arbre ---- */

static const char *const etKinds[] = {
    "n", "pre", "call", "tuple", "seq", "var", "word", "lit", "str", "cmd",
    "sub", NULL
};
static const int etArity[] = {4, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2};

static Tcl_Obj *ETNorm(Tcl_Interp *interp, Tcl_Obj *o, int depth);

/* une liste de nœuds, chacun mis en forme (NULL : erreur) */
static Tcl_Obj *
ETNormList(Tcl_Interp *interp, Tcl_Obj *l, int depth)
{
    Tcl_Obj **v, *r;
    Tcl_Size n, k;

    if (Tcl_ListObjGetElements(interp, ETContent(l), &n, &v) != TCL_OK) {
	return NULL;
    }
    r = Tcl_NewListObj(0, NULL);
    for (k = 0; k < n; k++) {
	Tcl_Obj *e = ETNorm(interp, v[k], depth + 1);

	if (e == NULL) {
	    TclDiscard(r);
	    return NULL;
	}
	Tcl_ListObjAppendElement(NULL, r, e);
    }
    return r;
}

/* le nœud o en arbre étiqueté : gardé s'il en est un (ses fils mis en
 * forme), lu comme un texte source sinon. Une nouvelle valeur (compte 0),
 * ou NULL avec un message. */
static Tcl_Obj *
ETNorm(Tcl_Interp *interp, Tcl_Obj *o, int depth)
{
    Tcl_Obj **v, *c = ETContent(o), *e[4];
    Tcl_Size n, len;
    const char *s;
    int k;

    if (depth > 1000) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "expression tree nested too deeply", -1));
	}
	return NULL;
    }
    if (Tcl_ListObjGetElements(NULL, c, &n, &v) == TCL_OK && n >= 2) {
	const char *kd = Tcl_GetString(v[0]);

	for (k = 0; etKinds[k] != NULL; k++) {
	    if (strcmp(kd, etKinds[k]) == 0) {
		break;
	    }
	}
	if (etKinds[k] != NULL && n == etArity[k]) {
	    switch (k) {
	    case 0:			/* n */
		e[0] = v[0];
		e[1] = ETNorm(interp, v[1], depth + 1);
		e[2] = v[2];
		e[3] = e[1] ? ETNorm(interp, v[3], depth + 1) : NULL;
		if (e[3] == NULL) {
		    if (e[1] != NULL) {
			TclDiscard(e[1]);
		    }
		    return NULL;
		}
		return Tcl_NewListObj(4, e);
	    case 1:			/* pre */
	    case 2:			/* call */
		e[0] = v[0];
		e[1] = v[1];
		e[2] = (k == 1) ? ETNorm(interp, v[2], depth + 1)
			: ETNormList(interp, v[2], depth);
		return e[2] ? Tcl_NewListObj(3, e) : NULL;
	    case 3:			/* tuple */
	    case 4:			/* seq */
	    case 10:			/* sub */
		e[0] = v[0];
		e[1] = (k == 10) ? ETNorm(interp, v[1], depth + 1)
			: ETNormList(interp, v[1], depth);
		return e[1] ? Tcl_NewListObj(2, e) : NULL;
	    case 9:			/* cmd : ses mots source */
		e[0] = v[0];
		e[1] = ETContent(v[1]);
		if (e[1]->bytes != NULL
			|| !TclHasInternalRep(e[1], &tclListType)) {
		    s = Tcl_GetStringFromObj(e[1], &len);
		    e[1] = TclWordsOfText(interp, s, len);
		    if (e[1] == NULL) {
			return NULL;
		    }
		} else {
		    e[1] = Tcl_DuplicateObj(e[1]);
		}
		return Tcl_NewListObj(2, e);
	    default:			/* une feuille */
		e[0] = v[0];
		e[1] = Tcl_DuplicateObj(ETContent(v[1]));
		return Tcl_NewListObj(2, e);
	    }
	}
    }
    s = Tcl_GetStringFromObj(o, &len);	/* un texte source */
    return TclExprTreeOfText(interp, s, len);
}

/* la valeur content (privée) d'un type expr, ou d'une liste d'expr, mise
 * en arbre étiqueté sur place. TCL_OK si tp n'est ni l'un ni l'autre. */
int
TclExprTreeNormalize(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *content)
{
    const TclType *root;
    Tcl_Obj *r, **v;
    Tcl_Size n, len;
    const char *s;

    if (tp == NULL || Tcl_IsShared(content)) {
	return TCL_OK;
    }
    if (tp->reserved == TCLT_RESERVED_SCRIPT && !TclIsAnnotated(content)
	    && !(content->bytes == NULL
	    && TclHasInternalRep(content, &tclListType))) {
	/* 14 décembre : un texte devient un script, commande par commande :
	 * chacune un command/words (ses mots source, substitués à
	 * l'évaluation). Une liste bâtie sans texte est déjà des commandes. */
	r = TclScriptOfText(interp, Tcl_GetString(content),
		Tcl_GetCharLength(content) >= 0 ? (Tcl_Size) strlen(
		Tcl_GetString(content)) : 0);
	if (r == NULL) {
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(r);
	Tcl_ListObjGetElements(NULL, r, &n, &v);
	Tcl_SetListObj(content, n, v);
	Tcl_DecrRefCount(r);
	return TCL_OK;
    }
    if (TclTypeIsWords(tp)) {
	/* un texte : une commande, lue en mots. Une liste bâtie sans texte
	 * (les commandes de liste, un chemin) est déjà des mots ; un texte,
	 * même déjà lu comme liste ailleurs, se relit en commande (sa
	 * chaîne est la commande) */
	if (TclIsAnnotated(content)) {
	    return TCL_OK;
	}
	if (content->bytes == NULL && TclHasInternalRep(content, &tclListType)) {
	    return TCL_OK;		/* une liste bâtie : déjà des mots */
	}
	s = Tcl_GetStringFromObj(content, &len);
	r = TclWordsOfText(interp, s, len);
	if (r == NULL) {
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(r);
	Tcl_ListObjGetElements(NULL, r, &n, &v);
	Tcl_SetListObj(content, n, v);
	Tcl_DecrRefCount(r);
	return TCL_OK;
    }
    if (tp->kind == TCLT_LIST && tp->elem != NULL) {
	root = TclTypeSumRoot(tp->elem);
	if (root == NULL || root->kind != TCLT_SUM
		|| root->reserved != TCLT_RESERVED_EXPR) {
	    return TCL_OK;
	}
	r = ETNormList(interp, content, 0);
    } else {
	root = TclTypeSumRoot(tp);
	if (root == NULL || root->kind != TCLT_SUM
		|| root->reserved != TCLT_RESERVED_EXPR
		|| TclIsAnnotated(content)) {
	    return TCL_OK;
	}
	r = ETNorm(interp, content, 0);
    }
    if (r == NULL) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(r);
    Tcl_ListObjGetElements(NULL, r, &n, &v);
    Tcl_SetListObj(content, n, v);
    Tcl_DecrRefCount(r);
    return TCL_OK;
}

/* le type réservé expr (ou une de ses variantes) ? */
int
TclTypeIsExpr(const TclType *tp)
{
    const TclType *root = (tp != NULL) ? TclTypeSumRoot(tp) : NULL;

    return root != NULL && root->kind == TCLT_SUM
	    && root->reserved == TCLT_RESERVED_EXPR;
}

/*
 * 13 décembre : les mots source d'une commande (le type réservé words, la
 * variante command/words, le membre script d'un nœud cmd d'expr). Une liste
 * dont chaque élément est le TEXTE SOURCE d'un mot ($L, "x $y", {a b},
 * {~}^b, [f $x]) : les substitutions se font à l'évaluation. La chaîne
 * d'une valeur words est la commande (les mots joints) ; un texte qui
 * n'est pas déjà une liste est lu comme une commande.
 */
int
TclTypeIsWords(const TclType *tp)
{
    return tp != NULL && tp->reserved == TCLT_RESERVED_WORDS;
}

/* les mots source d'une commande écrite en texte, ou NULL (message) */
Tcl_Obj *
TclWordsOfText(Tcl_Interp *interp, const char *s, Tcl_Size len)
{
    Tcl_Parse p;
    Tcl_Obj *r;
    Tcl_Token *t;
    Tcl_Size i;
    const char *end = s + len, *q;

    r = Tcl_NewListObj(0, NULL);
    q = s;
    while (q < end && isspace(UCHAR(*q))) {
	q++;
    }
    if (q == end) {
	return r;			/* aucun mot */
    }
    if (Tcl_ParseCommand(interp, s, len, 0, &p) != TCL_OK) {
	TclDiscard(r);
	return NULL;
    }
    q = p.commandStart + p.commandSize;
    while (q < end && (isspace(UCHAR(*q)) || *q == ';')) {
	q++;
    }
    if (q < end) {
	Tcl_FreeParse(&p);
	TclDiscard(r);
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("words: \"%.*s\" holds "
		    "more than one command", (int) len, s));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "WORDS", (char *) NULL);
	}
	return NULL;
    }
    t = p.tokenPtr;
    for (i = 0; i < p.numWords; i++) {
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(t->start, t->size));
	t += 1 + t->numComponents;
    }
    Tcl_FreeParse(&p);
    return r;
}

/* la commande : les mots source joints (compte 0) */
Tcl_Obj *
TclWordsText(Tcl_Obj *words)
{
    Tcl_Obj **v, *r = Tcl_NewObj();
    Tcl_Size n, k;

    if (Tcl_ListObjGetElements(NULL, ETContent(words), &n, &v) != TCL_OK) {
	Tcl_AppendObjToObj(r, words);
	return r;
    }
    for (k = 0; k < n; k++) {
	if (k > 0) {
	    Tcl_AppendToObj(r, " ", 1);
	}
	Tcl_AppendObjToObj(r, v[k]);
    }
    return r;
}

/* le mot source qu'ajoute un argument d'une commande de liste : une valeur
 * protégée (elle redonne cette valeur), {words}X le source X tel quel, une
 * autre tête écrite devant la valeur protégée ({~}^b) */
Tcl_Obj *
TclWordsSourceOf(Tcl_Obj *v)
{
    Tcl_Obj *one, *r, *c = v;
    const char *h = NULL;

    if (TCL_WORD_P(v)) {
	h = Tcl_GetString(TCL_WORD_HEAD(v));
	c = TCL_WORD_CONTENT(v);
	if (strcmp(h, "words") == 0) {
	    return Tcl_NewStringObj(Tcl_GetString(c), -1);
	}
    }
    one = Tcl_NewListObj(1, &c);
    Tcl_IncrRefCount(one);
    r = Tcl_NewObj();
    if (h != NULL) {
	Tcl_AppendPrintfToObj(r, "{%s}", h);
    }
    Tcl_AppendObjToObj(r, one);
    Tcl_DecrRefCount(one);
    return r;
}

/* une valeur dont les éléments sont des mots source : de type words, ou un
 * appel command/words */
int
TclIsWordsValue(Tcl_Obj *a)
{
    TclType *tp = NULL;

    if (TclAnnotInfo(a, NULL, &tp, NULL, NULL) != 1 || tp == NULL) {
	return 0;
    }
    if (TclTypeIsWords(tp)) {
	return 1;
    }
    /* 13 décembre : un appel /s se complète en mots, comme /words */
    return TclTypedCommandKind(a) == 'w' || TclTypedCommandKind(a) == 's';
}


/*
 * 14 décembre : un texte lu en script : ses commandes (Tcl_ParseCommand,
 * commentaires sautés), chacune un command/words. Une liste (compte 0), ou
 * NULL (message).
 */
Tcl_Obj *
TclScriptOfText(Tcl_Interp *interp, const char *s, Tcl_Size len)
{
    const char *p = s, *end = s + len;
    Tcl_Obj *r = Tcl_NewListObj(0, NULL);
    TclType *ct = TclTypeParse(interp, "command", 7);
    int wi;

    if (ct == NULL) {
	TclDiscard(r);
	return NULL;
    }
    wi = (int) TclTypeFieldIndex(ct, "words");
    while (p < end) {
	Tcl_Parse ps;
	Tcl_Token *t;
	Tcl_Size i;

	if (Tcl_ParseCommand(interp, p, end - p, 0, &ps) != TCL_OK) {
	    TclDiscard(r);
	    return NULL;
	}
	if (ps.numWords > 0) {
	    Tcl_Obj *w = Tcl_NewListObj(0, NULL), *c;

	    t = ps.tokenPtr;
	    for (i = 0; i < ps.numWords; i++) {
		Tcl_ListObjAppendElement(NULL, w,
			Tcl_NewStringObj(t->start, t->size));
		t += 1 + t->numComponents;
	    }
	    Tcl_IncrRefCount(w);
	    c = TclNewAnnotated(interp, ct, wi, w);
	    Tcl_DecrRefCount(w);
	    Tcl_ListObjAppendElement(NULL, r, c);
	}
	p = ps.commandStart + ps.commandSize;
	Tcl_FreeParse(&ps);
	if (ps.commandSize == 0) {
	    break;
	}
    }
    return r;
}
