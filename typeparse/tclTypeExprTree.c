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
