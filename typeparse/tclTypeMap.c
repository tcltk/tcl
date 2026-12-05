/*
 * tclTypeMap.c --
 *
 *	« type map » : le lecteur des expressions (MProg), leur évaluation,
 *	les programmes en colonnes, flottants et linéaires, le profil des types,
 *	la voie des tuples et les relevés. TIP « Optimisations » (la commande
 *	elle-même relève de la TIP « Types »).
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

/*
 * ------------------------------------------------------------------------
 * 23/11 : type map VARS LISTE ?VARS LISTE ...? {(EXPR)}
 *
 * Applique une expression à chaque élément (les listes avancent ensemble ;
 * VARS découpe l'élément comme lassign). L'expression, si elle n'est faite
 * que de nombres, de variables, des opérateurs arithmétiques et de
 * comparaison, de ?: et des fonctions mathématiques usuelles, est compilée
 * une fois en un petit programme sur des nombres et évaluée en C, sans
 * objet ni passage par l'interpréteur. Tout élément que ce programme ne sait
 * pas traiter exactement comme expr (débordement, division par zéro,
 * résultat infini ou NaN, valeur qui n'est pas un nombre simple) est
 * évalué par expr ; une expression hors de ce sous-ensemble l'est pour
 * tous les éléments (la boucle reste en C). Les variables gardent, après la
 * commande, les valeurs du dernier élément (comme lmap). Résultat : une
 * list.double ou une list.int si tous les résultats en sont, sinon une
 * liste ordinaire.
 * ------------------------------------------------------------------------
 */

/* type map : petits entiers partagés dans un résultat en objets */
#define MAP_SMALL_LO (-256)
#define MAP_SMALL_HI 1023

const MapFuncDesc tclTypeMapFuncs[] = {
    {"abs", MF_ABS, 1, 1}, {"sqrt", MF_SQRT, 1, 1}, {"sin", MF_SIN, 1, 1},
    {"cos", MF_COS, 1, 1}, {"tan", MF_TAN, 1, 1}, {"asin", MF_ASIN, 1, 1},
    {"acos", MF_ACOS, 1, 1}, {"atan", MF_ATAN, 1, 1},
    {"sinh", MF_SINH, 1, 1}, {"cosh", MF_COSH, 1, 1},
    {"tanh", MF_TANH, 1, 1}, {"exp", MF_EXP, 1, 1}, {"log", MF_LOG, 1, 1},
    {"log10", MF_LOG10, 1, 1}, {"floor", MF_FLOOR, 1, 1},
    {"ceil", MF_CEIL, 1, 1}, {"round", MF_ROUND, 1, 1},
    {"int", MF_INT, 1, 1}, {"double", MF_DOUBLE, 1, 1},
    {"pow", MF_POWF, 2, 2}, {"atan2", MF_ATAN2, 2, 2},
    {"fmod", MF_FMOD, 2, 2}, {"hypot", MF_HYPOT, 2, 2},
    {"min", MF_MIN, 1, 8}, {"max", MF_MAX, 1, 8},
    {"vecIncr", MF_INCR, 2, 2},
    {NULL, 0, 0, 0}
};

static int
MNew(MProg *g, int kind)
{
    if (g->nn == g->cap) {
	g->cap = g->cap ? 2 * g->cap : 32;
	g->n = (MNode *) Tcl_Realloc(g->n, g->cap * sizeof(MNode));
    }
    memset(&g->n[g->nn], 0, sizeof(MNode));
    g->n[g->nn].kind = kind;
    return g->nn++;
}

static int
MSlot(MProg *g, const char *s, Tcl_Size len)
{
    int i;

    for (i = 0; i < g->nnames; i++) {
	Tcl_Size l;
	const char *t = Tcl_GetStringFromObj(g->names[i], &l);

	if (l == len && memcmp(t, s, len) == 0) {
	    return i;
	}
    }
    if (g->nnames == g->capNames) {
	g->capNames = g->capNames ? 2 * g->capNames : 8;
	g->names = (Tcl_Obj **) Tcl_Realloc(g->names,
		g->capNames * sizeof(Tcl_Obj *));
    }
    g->names[g->nnames] = Tcl_NewStringObj(s, len);
    Tcl_IncrRefCount(g->names[g->nnames]);
    return g->nnames++;
}

int
TclTypeMIdent(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
	    || (c >= '0' && c <= '9') || c == '_';
}

/*
 * v18n (4 décembre) : l'expression est lue par l'analyseur d'expr lui-même
 * (Tcl_ParseExpr), mise sous forme d'arbre canonique (TclTypeCEParseTok, comme le
 * graphe de forme de la ligne droite), puis traduite noeud par noeud. Les
 * priorités, les blancs, les parenthèses sont donc ceux d'expr, sans
 * seconde lecture. Le sous-ensemble est inchangé : nombres (entier ou
 * flottant), variables simples ${x}, opérateurs arithmétiques et de
 * comparaison, && || ! ?:, fonctions de tclTypeMapFuncs ; avec stmts, x = E et ;.
 * En plus : le raccourci [( E )], lu comme E.
 */

/* hors du sous-ensemble : la première partie est gardée */
static int
MBadTree(MProg *g, Tcl_Obj *t)
{
    if (!g->bad && g->badText == NULL) {
	g->badText = t;
	Tcl_IncrRefCount(t);
    } else if (t->refCount == 0) {
	Tcl_DecrRefCount(Tcl_NewListObj(1, &t));	/* (libéré) */
    }
    g->bad = 1;
    return -1;
}

static int MFromCT(MProg *g, CETree *ct, int i, int stmts, int depth);

/* (hors du sous-ensemble : le sous-arbre, en listes) */
static int
MBadCT(MProg *g, CETree *ct, int i)
{
    return MBadTree(g, TclTypeCTToList(ct, i));
}

/* le texte d'une expression : son arbre, traduit */
static int
MFromText(MProg *g, const char *text, Tcl_Size len, int stmts, int depth)
{
    CETree *ct;
    int r;

    if (len < 0) {
	len = (Tcl_Size) strlen(text);
    }
    if (depth > 200 || (ct = TclTypeCTOfText(NULL, text, len)) == NULL) {
	return MBadTree(g, Tcl_NewStringObj(text, len));
    }
    r = MFromCT(g, ct, 0, stmts, depth + 1);
    TclTypeCTRelease(ct);
    return g->bad ? -1 : r;
}

/* la lecture d'un programme (stmts : un corps, x = E et ;) ; -1 et g->bad
 * hors du sous-ensemble */
int
TclTypeMParse(MProg *g, const char *text, int stmts)
{
    return MFromText(g, text, -1, stmts, 0);
}

/* un nom simple (celui d'une variable lue ou affectée) */
int
TclTypeMName(const char *s, Tcl_Size len)
{
    Tcl_Size k;

    if (len == 0) {
	return 0;
    }
    for (k = 0; k < len; k++) {
	if (!TclTypeMIdent(s[k])) {
	    return 0;
	}
    }
    return 1;
}

static int
MFromCT(MProg *g, CETree *ct, int i, int stmts, int depth)
{
    const CTNode *nd = &ct->node[i];
    Tcl_Size tl, ol;
    const char *tx, *op;
    int r, kind;

    if (g->bad) {
	return -1;
    }
    if (depth > 400 || nd->kind == CT_EMPTY) {
	return MBadCT(g, ct, i);
    }
    if (nd->kind == CT_LEAF) {
	/* une feuille : son texte canonique */
	tx = CT_TEXT(ct, i);
	tl = CT_LEN(ct, i);
	while (tl > 0 && isspace(UCHAR(*tx))) {
	    tx++;
	    tl--;
	}
	while (tl > 0 && isspace(UCHAR(tx[tl - 1]))) {
	    tl--;
	}
	if (tl > 3 && tx[0] == '$' && tx[1] == '{' && tx[tl - 1] == '}') {
	    /* ${x} (pas ${a(i)}, ${::x} : expr) */
	    if (!TclTypeMName(tx + 2, tl - 3)) {
		return MBadCT(g, ct, i);
	    }
	    r = MNew(g, MN_VAR);
	    g->n[r].slot = MSlot(g, tx + 2, tl - 3);
	    return r;
	}
	if (tl > 6 && tx[0] == '"' && tx[1] == '[' && tx[2] == '('
		&& tx[tl - 3] == ')' && tx[tl - 2] == ']' && tx[tl - 1] == '"') {
	    /* [( E )] : E (comme l'analyseur d'expr, le crochet suivi de la
	     * parenthèse) */
	    return MFromText(g, tx + 3, tl - 6, stmts, depth + 1);
	}
	if (tl > 0 && tx[0] != '{' && tx[0] != '"' && tx[0] != '$') {
	    Tcl_Obj *o = Tcl_NewStringObj(tx, tl);
	    void *ptr;
	    int type;

	    Tcl_IncrRefCount(o);
	    r = -1;
	    if (Tcl_GetNumberFromObj(NULL, o, &ptr, &type) == TCL_OK
		    && (type == TCL_NUMBER_INT || type == TCL_NUMBER_DOUBLE)) {
		r = MNew(g, MN_CONST);
		if (type == TCL_NUMBER_INT) {
		    g->n[r].k.w = *(Tcl_WideInt *) ptr;
		} else {
		    g->n[r].k.isD = 1;
		    g->n[r].k.d = *(double *) ptr;
		}
		if (g->rawConst == NULL && !TclTypeMCanonText(o)) {
		    g->rawConst = Tcl_NewStringObj(tx, tl);
		    Tcl_IncrRefCount(g->rawConst);
		}
	    }
	    Tcl_DecrRefCount(o);
	    return (r < 0) ? MBadCT(g, ct, i) : r;
	}
	return MBadCT(g, ct, i);	/* {texte}, "[f ...]", ${a(i)}... */
    }
    op = CT_TEXT(ct, i);
    ol = CT_LEN(ct, i);
    if (nd->kind == CT_PRE) {
	/* {} op X : un unaire, ou une fonction et ses arguments */
	if (ol == 1 && (op[0] == '-' || op[0] == '+' || op[0] == '!')) {
	    int a = MFromCT(g, ct, CT_X(ct, i), stmts, depth + 1);

	    if (a < 0) {
		return -1;
	    }
	    r = MNew(g, (op[0] == '-') ? MN_NEG : (op[0] == '+') ? MN_POS
		    : MN_NOT);
	    g->n[r].a = a;
	    return r;
	}
	{
	    int args[9], c = CT_X(ct, i), k, na = 0, fn, av[8];

	    for (k = 0; tclTypeMapFuncs[k].name; k++) {
		if ((Tcl_Size) strlen(tclTypeMapFuncs[k].name) == ol
			&& memcmp(tclTypeMapFuncs[k].name, op, (size_t) ol) == 0) {
		    break;
		}
	    }
	    if (tclTypeMapFuncs[k].name == NULL) {
		return MBadCT(g, ct, i);	/* ~, (), une autre fonction */
	    }
	    fn = k;
	    /* les arguments : une chaîne de « , » à gauche */
	    if (ct->node[c].kind != CT_EMPTY) {
		for (;;) {
		    if (na == 9) {
			return MBadCT(g, ct, i);
		    }
		    if (ct->node[c].kind == CT_BIN && TclTypeCTIsOp(ct, c, ",")) {
			args[na++] = CT_R(ct, c);
			c = CT_L(ct, c);
			continue;
		    }
		    args[na++] = c;
		    break;
		}
	    }
	    if (na < tclTypeMapFuncs[fn].minArgs || na > tclTypeMapFuncs[fn].maxArgs
		    || na > 8) {
		return MBadCT(g, ct, i);
	    }
	    for (k = 0; k < na; k++) {	/* (dans l'ordre écrit) */
		if ((av[k] = MFromCT(g, ct, args[na - 1 - k], stmts,
			depth + 1)) < 0) {
		    return -1;
		}
	    }
	    r = MNew(g, MN_FUNC);
	    g->n[r].fn = tclTypeMapFuncs[fn].fn;
	    g->n[r].nargs = na;
	    for (k = 0; k < na; k++) {
		g->n[r].args[k] = av[k];
	    }
	    return r;
	}
    }
    /* CT_BIN : {L op R} */
    if (ol == 1 && op[0] == '?') {
	int col = CT_R(ct, i), c, a, b;

	if (!(ct->node[col].kind == CT_BIN && TclTypeCTIsOp(ct, col, ":"))) {
	    return MBadCT(g, ct, i);
	}
	if ((c = MFromCT(g, ct, CT_L(ct, i), stmts, depth + 1)) < 0
		|| (a = MFromCT(g, ct, CT_L(ct, col), stmts, depth + 1)) < 0
		|| (b = MFromCT(g, ct, CT_R(ct, col), stmts, depth + 1)) < 0) {
	    return -1;
	}
	r = MNew(g, MN_COND);
	g->n[r].a = c;
	g->n[r].b = a;
	g->n[r].c = b;
	return r;
    }
    if (stmts && ol == 1 && op[0] == '=') {
	/* v = E (v : un nom nu) */
	int slot, a, l = CT_L(ct, i);

	if (ct->node[l].kind != CT_LEAF) {
	    return MBadCT(g, ct, i);	/* (a, b) = ... */
	}
	tx = CT_TEXT(ct, l);
	tl = CT_LEN(ct, l);
	if (!TclTypeMName(tx, tl) || (tx[0] >= '0' && tx[0] <= '9')) {
	    return MBadCT(g, ct, i);	/* ${v} = ... */
	}
	slot = MSlot(g, tx, tl);
	if ((a = MFromCT(g, ct, CT_R(ct, i), stmts, depth + 1)) < 0) {
	    return -1;
	}
	r = MNew(g, MN_ASSIGN);
	g->n[r].slot = slot;
	g->n[r].a = a;
	return r;
    }
    if (stmts && ol == 1 && op[0] == ';') {
	int a, b, rr = CT_R(ct, i);

	if ((a = MFromCT(g, ct, CT_L(ct, i), stmts, depth + 1)) < 0) {
	    return -1;
	}
	if (ct->node[rr].kind == CT_EMPTY) {
	    return a;			/* (un ; final) */
	}
	if ((b = MFromCT(g, ct, rr, stmts, depth + 1)) < 0) {
	    return -1;
	}
	r = MNew(g, MN_SEQ);
	g->n[r].a = a;
	g->n[r].b = b;
	return r;
    }
#define MOP(s_, k_) \
    if (ol == (Tcl_Size) strlen(s_) && memcmp(op, s_, (size_t) ol) == 0) { \
	kind = k_;							\
    } else
    MOP("+", MN_ADD) MOP("-", MN_SUB) MOP("*", MN_MUL) MOP("/", MN_DIV)
    MOP("%", MN_MOD) MOP("**", MN_POW) MOP("<", MN_LT) MOP("<=", MN_LE)
    MOP(">", MN_GT) MOP(">=", MN_GE) MOP("==", MN_EQ) MOP("!=", MN_NE)
    MOP("&&", MN_AND) MOP("||", MN_OR) {
	return MBadCT(g, ct, i);	/* eq, in, &, <<, = hors corps... */
    }
#undef MOP
    {
	int a, b;

	if ((a = MFromCT(g, ct, CT_L(ct, i), stmts, depth + 1)) < 0
		|| (b = MFromCT(g, ct, CT_R(ct, i), stmts, depth + 1)) < 0) {
	    return -1;
	}
	r = MNew(g, kind);
	g->n[r].a = a;
	g->n[r].b = b;
	return r;
    }
}

/* Évaluation. 0 : l'élément passe par expr (débordement, division par zéro,
 * résultat non fini...). */

#define MD(x) ((x).isD ? (x).d : (double) (x).w)
static int
MTruth(MNum x)
{
    return x.isD ? (x.d != 0.0) : (x.w != 0);
}

static int
MFinite(double d)
{
    return !isnan(d) && !isinf(d);
}

/* a < b (-1), = (0), > (1) ; 2 : comparaison qui ne serait pas exacte */
static int
MCmp(MNum a, MNum b)
{
    if (!a.isD && !b.isD) {
	return (a.w < b.w) ? -1 : (a.w > b.w);
    }
    if ((!a.isD && (a.w > M_EXACT || a.w < -M_EXACT))
	    || (!b.isD && (b.w > M_EXACT || b.w < -M_EXACT))) {
	return 2;
    }
    {
	double x = MD(a), y = MD(b);

	if (isnan(x) || isnan(y)) {
	    return 2;
	}
	return (x < y) ? -1 : (x > y);
    }
}

/* v18m : une fonction sur ses arguments déjà calculés (MEvalFunc, et le
 * programme linéaire de la voie complexe) */
static int
MFuncApply(int fn, int nargs, const MNum *v, MNum *out)
{
    int c;
	int k;
	double d, r;

	d = MD(v[0]);
	out->isD = 1;
	switch (fn) {
	case MF_INCR:
	    /* incr : deux entiers, sans débordement ; sinon la boucle
	     * ordinaire (qui donne l'erreur d'incr, ou le grand entier) */
	    if (v[0].isD || v[1].isD || (v[1].w > 0 && v[0].w > WIDE_MAX - v[1].w)
		    || (v[1].w < 0 && v[0].w < WIDE_MIN - v[1].w)) {
		return 0;
	    }
	    out->isD = 0;
	    out->w = v[0].w + v[1].w;
	    return 1;
	case MF_ABS:
	    if (!v[0].isD) {
		if (v[0].w == WIDE_MIN) {
		    return 0;
		}
		out->isD = 0;
		out->w = v[0].w < 0 ? -v[0].w : v[0].w;
		return 1;
	    }
	    r = fabs(d);
	    break;
	case MF_SQRT:
	    if (d < 0 || (!v[0].isD && v[0].w > M_EXACT)) {
		return 0;
	    }
	    r = sqrt(d);
	    break;
	case MF_SIN: r = sin(d); break;
	case MF_COS: r = cos(d); break;
	case MF_TAN: r = tan(d); break;
	case MF_ASIN: r = asin(d); break;
	case MF_ACOS: r = acos(d); break;
	case MF_ATAN: r = atan(d); break;
	case MF_SINH: r = sinh(d); break;
	case MF_COSH: r = cosh(d); break;
	case MF_TANH: r = tanh(d); break;
	case MF_EXP: r = exp(d); break;
	case MF_LOG:
	    if (d <= 0) {
		return 0;
	    }
	    r = log(d);
	    break;
	case MF_LOG10:
	    if (d <= 0) {
		return 0;
	    }
	    r = log10(d);
	    break;
	case MF_FLOOR:
	    if (!v[0].isD && (v[0].w > M_EXACT || v[0].w < -M_EXACT)) {
		return 0;
	    }
	    r = floor(d);
	    break;
	case MF_CEIL:
	    if (!v[0].isD && (v[0].w > M_EXACT || v[0].w < -M_EXACT)) {
		return 0;
	    }
	    r = ceil(d);
	    break;
	case MF_DOUBLE:
	    if (!v[0].isD && (v[0].w > M_EXACT || v[0].w < -M_EXACT)) {
		return 0;
	    }
	    r = d;
	    break;
	case MF_ROUND:
	case MF_INT:
	    if (!v[0].isD) {
		*out = v[0];
		return 1;
	    }
	    if (!MFinite(d) || d >= 9.2e18 || d <= -9.2e18) {
		return 0;
	    }
	    if (fn == MF_INT) {
		out->w = (Tcl_WideInt) d;	/* troncature, comme int() */
	    } else {
		/* round() : le plus proche, les demis loin de zéro */
		double f = floor(d), frac = d - f;

		if (d < 0) {
		    double af = floor(-d), afrac = -d - af;

		    out->w = -(Tcl_WideInt) ((afrac >= 0.5) ? af + 1 : af);
		} else {
		    out->w = (Tcl_WideInt) ((frac >= 0.5) ? f + 1 : f);
		}
	    }
	    out->isD = 0;
	    return 1;
	case MF_POWF:
	case MF_ATAN2:
	case MF_FMOD:
	case MF_HYPOT: {
	    double e = MD(v[1]);

	    if ((!v[0].isD && (v[0].w > M_EXACT || v[0].w < -M_EXACT))
		    || (!v[1].isD && (v[1].w > M_EXACT
			|| v[1].w < -M_EXACT))) {
		return 0;
	    }
	    if (fn == MF_FMOD && e == 0.0) {
		return 0;
	    }
	    r = (fn == MF_POWF) ? pow(d, e) : (fn == MF_ATAN2)
		    ? atan2(d, e) : (fn == MF_FMOD) ? fmod(d, e)
		    : hypot(d, e);
	    break;
	}
	case MF_MIN:
	case MF_MAX:
	    *out = v[0];
	    for (k = 1; k < nargs; k++) {
		c = MCmp(v[k], *out);
		if (c == 2) {
		    return 0;
		}
		if (fn == MF_MIN ? c < 0 : c > 0) {
		    *out = v[k];
		}
	    }
	    return 1;
	default:
	    return 0;
	}
	if (!MFinite(r) || (!v[0].isD && fn != MF_ABS
		&& (v[0].w > M_EXACT || v[0].w < -M_EXACT))) {
	    return 0;
	}
	out->d = r;
	return 1;
    }

static int
MEvalFunc(const MProg *g, const MNode *nd, const MNum *vars, MNum *out)
{
    MNum v[8];
    int k;

    for (k = 0; k < nd->nargs; k++) {
	if (!TclTypeMEval(g, nd->args[k], vars, &v[k])) {
	    return 0;
	}
    }
    return MFuncApply(nd->fn, nd->nargs, v, out);
}

/* v18m : une opération binaire sur ses opérandes calculés (TclTypeMEval, et le
 * programme linéaire de la voie complexe) */
static int
MBinApply(int kind, MNum a, MNum b, MNum *out)
{
    int c;

    switch (kind) {
    case MN_LT: case MN_LE: case MN_GT: case MN_GE: case MN_EQ: case MN_NE:
	c = MCmp(a, b);
	if (c == 2) {
	    return 0;
	}
	out->isD = 0;
	out->w = (kind == MN_LT) ? c < 0 : (kind == MN_LE) ? c <= 0
		: (kind == MN_GT) ? c > 0 : (kind == MN_GE) ? c >= 0
		: (kind == MN_EQ) ? c == 0 : c != 0;
	return 1;
    default:
	break;
    }
    if (!a.isD && !b.isD) {
	Tcl_WideInt r;

	out->isD = 0;
	switch (kind) {
	case MN_ADD:
	    if (__builtin_add_overflow(a.w, b.w, &r)) {
		return 0;
	    }
	    break;
	case MN_SUB:
	    if (__builtin_sub_overflow(a.w, b.w, &r)) {
		return 0;
	    }
	    break;
	case MN_MUL:
	    if (__builtin_mul_overflow(a.w, b.w, &r)) {
		return 0;
	    }
	    break;
	case MN_DIV:
	case MN_MOD: {
	    Tcl_WideInt q, m;

	    if (b.w == 0 || (a.w == WIDE_MIN && b.w == -1)) {
		return 0;
	    }
	    q = a.w / b.w;
	    m = a.w % b.w;
	    if (m != 0 && ((m < 0) != (b.w < 0))) {
		q--;			/* vers -inf, comme expr */
		m += b.w;
	    }
	    r = (kind == MN_DIV) ? q : m;
	    break;
	}
	default:
	    return 0;			/* ** entier : expr */
	}
	out->w = r;
	return 1;
    }
    if ((!a.isD && (a.w > M_EXACT || a.w < -M_EXACT))
	    || (!b.isD && (b.w > M_EXACT || b.w < -M_EXACT))) {
	return 0;
    }
    {
	double x = MD(a), y = MD(b), r;

	switch (kind) {
	case MN_ADD: r = x + y; break;
	case MN_SUB: r = x - y; break;
	case MN_MUL: r = x * y; break;
	case MN_DIV:
	    if (y == 0.0) {
		return 0;
	    }
	    r = x / y;
	    break;
	case MN_POW:
	    r = pow(x, y);
	    break;
	default:
	    return 0;			/* % flottant : expr (erreur) */
	}
	if (!MFinite(r)) {
	    return 0;
	}
	out->isD = 1;
	out->d = r;
	return 1;
    }
}

int
TclTypeMEval(const MProg *g, int i, const MNum *vars, MNum *out)
{
    const MNode *nd = &g->n[i];
    MNum a, b;

    switch (nd->kind) {
    case MN_CONST:
	*out = nd->k;
	return 1;
    case MN_VAR:
	*out = vars[nd->slot];
	return 1;
    case MN_NEG:
	if (!TclTypeMEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	if (a.isD) {
	    out->isD = 1;
	    out->d = -a.d;
	    return 1;
	}
	if (a.w == WIDE_MIN) {
	    return 0;
	}
	out->isD = 0;
	out->w = -a.w;
	return 1;
    case MN_POS:
	return TclTypeMEval(g, nd->a, vars, out);
    case MN_NOT:
	if (!TclTypeMEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	out->isD = 0;
	out->w = !MTruth(a);
	return 1;
    case MN_AND:
    case MN_OR:
	if (!TclTypeMEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	out->isD = 0;
	if (nd->kind == MN_AND ? !MTruth(a) : MTruth(a)) {
	    out->w = (nd->kind == MN_OR);
	    return 1;
	}
	if (!TclTypeMEval(g, nd->b, vars, &b)) {
	    return 0;
	}
	out->w = MTruth(b);
	return 1;
    case MN_COND:
	if (!TclTypeMEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	return TclTypeMEval(g, MTruth(a) ? nd->b : nd->c, vars, out);
    case MN_FUNC:
	return MEvalFunc(g, nd, vars, out);
    case MN_ASSIGN:
	/* v18l : les variables d'un corps sont à nous (VecScriptLoop) */
	if (!TclTypeMEval(g, nd->a, vars, out)) {
	    return 0;
	}
	((MNum *) vars)[nd->slot] = *out;
	return 1;
    case MN_SEQ:
	if (!TclTypeMEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	return TclTypeMEval(g, nd->b, vars, out);
    default:
	break;
    }

    /* binaires */
    if (!TclTypeMEval(g, nd->a, vars, &a) || !TclTypeMEval(g, nd->b, vars, &b)) {
	return 0;
    }
    return MBinApply(nd->kind, a, b, out);
}

/*
 * v18m : le programme linéaire de la voie complexe. L'arbre du corps
 * (TclTypeMEval, récursif, un noeud à la fois) traduit une fois en une suite
 * d'opérations sur une pile de nombres, avec des sauts pour ?:, && et ||.
 * Chaque opération applique exactement la règle de TclTypeMEval (MBinApply,
 * MFuncApply) : même résultat, même refus. La pile est bornée (64).
 */
enum {
    ML_CONST, ML_VAR, ML_NEG, ML_NOT, ML_BIN, ML_FUNC, ML_ANDJ, ML_ORJ,
    ML_TRUTH, ML_JFALSE, ML_JMP, ML_STORE, ML_POP
};

static int
MLEmit(MLProg *p, int op, int arg, int n, int delta)
{
    if (p->nops == p->cap) {
	p->cap = p->cap ? 2 * p->cap : 32;
	p->ops = (MLOp *) Tcl_Realloc(p->ops, p->cap * sizeof(MLOp));
    }
    memset(&p->ops[p->nops], 0, sizeof(MLOp));
    p->ops[p->nops].op = op;
    p->ops[p->nops].arg = arg;
    p->ops[p->nops].n = n;
    p->depth += delta;
    if (p->depth > p->maxDepth) {
	p->maxDepth = p->depth;
    }
    return p->nops++;
}

void
TclTypeMLCompile(const MProg *g, int i, MLProg *p)
{
    const MNode *nd = &g->n[i];
    int j1, j2, k, d0;

    if (p->bad) {
	return;
    }
    switch (nd->kind) {
    case MN_CONST:
	j1 = MLEmit(p, ML_CONST, 0, 0, 1);
	p->ops[j1].k = nd->k;
	return;
    case MN_VAR:
	MLEmit(p, ML_VAR, nd->slot, 0, 1);
	return;
    case MN_POS:
	TclTypeMLCompile(g, nd->a, p);
	return;
    case MN_NEG:
	TclTypeMLCompile(g, nd->a, p);
	MLEmit(p, ML_NEG, 0, 0, 0);
	return;
    case MN_NOT:
	TclTypeMLCompile(g, nd->a, p);
	MLEmit(p, ML_NOT, 0, 0, 0);
	return;
    case MN_AND:
    case MN_OR:
	TclTypeMLCompile(g, nd->a, p);
	j1 = MLEmit(p, nd->kind == MN_AND ? ML_ANDJ : ML_ORJ, 0, 0, -1);
	TclTypeMLCompile(g, nd->b, p);
	MLEmit(p, ML_TRUTH, 0, 0, 0);
	p->ops[j1].n = p->nops;
	return;
    case MN_COND:
	TclTypeMLCompile(g, nd->a, p);
	j1 = MLEmit(p, ML_JFALSE, 0, 0, -1);
	d0 = p->depth;
	TclTypeMLCompile(g, nd->b, p);
	j2 = MLEmit(p, ML_JMP, 0, 0, 0);
	p->ops[j1].n = p->nops;
	p->depth = d0;
	TclTypeMLCompile(g, nd->c, p);
	p->ops[j2].n = p->nops;
	return;
    case MN_FUNC:
	if (nd->nargs < 1 || nd->nargs > 8) {
	    p->bad = 1;
	    return;
	}
	for (k = 0; k < nd->nargs; k++) {
	    TclTypeMLCompile(g, nd->args[k], p);
	}
	MLEmit(p, ML_FUNC, nd->fn, nd->nargs, 1 - nd->nargs);
	return;
    case MN_ASSIGN:
	TclTypeMLCompile(g, nd->a, p);
	MLEmit(p, ML_STORE, nd->slot, 0, 0);
	return;
    case MN_SEQ:
	TclTypeMLCompile(g, nd->a, p);
	MLEmit(p, ML_POP, 0, 0, -1);
	TclTypeMLCompile(g, nd->b, p);
	return;
    case MN_ADD: case MN_SUB: case MN_MUL: case MN_DIV: case MN_MOD:
    case MN_POW: case MN_LT: case MN_LE: case MN_GT: case MN_GE:
    case MN_EQ: case MN_NE:
	TclTypeMLCompile(g, nd->a, p);
	TclTypeMLCompile(g, nd->b, p);
	MLEmit(p, ML_BIN, nd->kind, 0, -1);
	return;
    default:
	p->bad = 1;
	return;
    }
}

/* 1 : fait (les affectations dans vars) ; 0 : refus (comme TclTypeMEval) */
int
TclTypeMLRun(const MLProg *p, MNum *vars)
{
    MNum st[64], r;
    int sp = 0, pc = 0;

    while (pc < p->nops) {
	const MLOp *o = &p->ops[pc++];

	switch (o->op) {
	case ML_CONST:
	    st[sp++] = o->k;
	    break;
	case ML_VAR:
	    st[sp++] = vars[o->arg];
	    break;
	case ML_NEG: {
	    MNum *a = &st[sp - 1];

	    if (a->isD) {
		a->d = -a->d;
	    } else {
		if (a->w == WIDE_MIN) {
		    return 0;
		}
		a->w = -a->w;
	    }
	    break;
	}
	case ML_NOT:
	    st[sp - 1].w = !MTruth(st[sp - 1]);
	    st[sp - 1].isD = 0;
	    break;
	case ML_BIN: {
	    MNum *x = &st[sp - 2], *y = &st[sp - 1];

	    /* les cas courants en ligne (même règle que MBinApply) */
	    if (x->isD && y->isD && !isnan(x->d) && !isnan(y->d)) {
		double a = x->d, c = y->d, q;

		switch (o->arg) {
		case MN_ADD: q = a + c; goto dbl;
		case MN_SUB: q = a - c; goto dbl;
		case MN_MUL: q = a * c; goto dbl;
		case MN_LT: x->isD = 0; x->w = a < c; sp--; continue;
		case MN_LE: x->isD = 0; x->w = a <= c; sp--; continue;
		case MN_GT: x->isD = 0; x->w = a > c; sp--; continue;
		case MN_GE: x->isD = 0; x->w = a >= c; sp--; continue;
		default: break;
		}
		goto general;
	      dbl:
		if (!MFinite(q)) {
		    return 0;
		}
		x->d = q;
		sp--;
		continue;
	    } else if (!x->isD && !y->isD) {
		Tcl_WideInt a = x->w, c = y->w;

		switch (o->arg) {
		case MN_LT: x->w = a < c; sp--; continue;
		case MN_LE: x->w = a <= c; sp--; continue;
		case MN_GT: x->w = a > c; sp--; continue;
		case MN_GE: x->w = a >= c; sp--; continue;
		case MN_EQ: x->w = a == c; sp--; continue;
		case MN_NE: x->w = a != c; sp--; continue;
		default: break;
		}
	    }
	  general:
	    if (!MBinApply(o->arg, *x, *y, &r)) {
		return 0;
	    }
	    st[--sp - 1] = r;
	    break;
	}
	case ML_FUNC:
	    sp -= o->n;
	    if (!MFuncApply(o->arg, o->n, &st[sp], &r)) {
		return 0;
	    }
	    st[sp++] = r;
	    break;
	case ML_ANDJ:
	    if (!MTruth(st[sp - 1])) {
		st[sp - 1].isD = 0;
		st[sp - 1].w = 0;
		pc = o->n;
	    } else {
		sp--;
	    }
	    break;
	case ML_ORJ:
	    if (MTruth(st[sp - 1])) {
		st[sp - 1].isD = 0;
		st[sp - 1].w = 1;
		pc = o->n;
	    } else {
		sp--;
	    }
	    break;
	case ML_TRUTH:
	    st[sp - 1].w = MTruth(st[sp - 1]);
	    st[sp - 1].isD = 0;
	    break;
	case ML_JFALSE:
	    if (!MTruth(st[--sp])) {
		pc = o->n;
	    }
	    break;
	case ML_JMP:
	    pc = o->n;
	    break;
	case ML_STORE:
	    vars[o->arg] = st[sp - 1];
	    break;
	default:			/* ML_POP */
	    sp--;
	    break;
	}
    }
    return 1;
}

void
TclTypeMLFree(MLProg *p)
{
    if (p->ops != NULL) {
	Tcl_Free(p->ops);
    }
    memset(p, 0, sizeof(*p));
}

/* 1 : flottant ; 0 : entier (constante) ; -1 : hors du programme */
int
TclTypeMDType(const MProg *g, int i)
{
    const MNode *nd = &g->n[i];
    int a, b;

    switch (nd->kind) {
    case MN_VAR:
	return 1;
    case MN_CONST:
	return nd->k.isD ? 1 : (nd->k.w <= M_EXACT && nd->k.w >= -M_EXACT)
		? 0 : -1;
    case MN_NEG:
    case MN_POS:
	return TclTypeMDType(g, nd->a) == 1 ? 1 : -1;
    case MN_ADD: case MN_SUB: case MN_MUL: case MN_DIV: case MN_POW:
	a = TclTypeMDType(g, nd->a);
	b = TclTypeMDType(g, nd->b);
	if (a < 0 || b < 0 || (a == 0 && b == 0)) {
	    return -1;
	}
	return 1;
    case MN_ASSIGN:			/* v18m : la voie complexe */
	return TclTypeMDType(g, nd->a) == 1 ? 1 : -1;
    case MN_SEQ:
	return (TclTypeMDType(g, nd->a) == 1 && TclTypeMDType(g, nd->b) == 1) ? 1 : -1;
    case MN_FUNC:
	switch (nd->fn) {
	case MF_SQRT: case MF_SIN: case MF_COS: case MF_TAN: case MF_ASIN:
	case MF_ACOS: case MF_ATAN: case MF_SINH: case MF_COSH:
	case MF_TANH: case MF_EXP: case MF_LOG: case MF_LOG10:
	case MF_FLOOR: case MF_CEIL: case MF_DOUBLE: case MF_ABS:
	    return TclTypeMDType(g, nd->args[0]) == 1 ? 1 : -1;
	case MF_POWF: case MF_ATAN2: case MF_FMOD: case MF_HYPOT:
	    return (TclTypeMDType(g, nd->args[0]) == 1 && TclTypeMDType(g, nd->args[1]) == 1)
		    ? 1 : -1;
	default:
	    return -1;
	}
    default:
	return -1;
    }
}

static void
MDEmit(MDProg *d, int op, int arg, double k, int delta)
{
    if (d->nops == d->cap) {
	d->cap = d->cap ? 2 * d->cap : 16;
	d->ops = (MDOp *) Tcl_Realloc(d->ops, d->cap * sizeof(MDOp));
    }
    d->ops[d->nops].op = op;
    d->ops[d->nops].arg = arg;
    d->ops[d->nops].k = k;
    d->ops[d->nops].w = 0;
    d->nops++;
    d->depth += delta;
    if (d->depth > d->maxDepth) {
	d->maxDepth = d->depth;
    }
}

void
TclTypeMDCompile(const MProg *g, int i, MDProg *d)
{
    const MNode *nd = &g->n[i];

    switch (nd->kind) {
    case MN_VAR:
	MDEmit(d, MD_VAR, nd->slot, 0, 1);
	return;
    case MN_CONST:
	MDEmit(d, MD_CONST, 0, nd->k.isD ? nd->k.d : (double) nd->k.w, 1);
	return;
    case MN_POS:
	TclTypeMDCompile(g, nd->a, d);
	return;
    case MN_ASSIGN:			/* v18m */
	TclTypeMDCompile(g, nd->a, d);
	MDEmit(d, MD_STORE, nd->slot, 0, 0);
	return;
    case MN_SEQ:
	TclTypeMDCompile(g, nd->a, d);
	MDEmit(d, MD_POP, 0, 0, -1);
	TclTypeMDCompile(g, nd->b, d);
	return;
    case MN_NEG:
	TclTypeMDCompile(g, nd->a, d);
	MDEmit(d, MD_NEG, 0, 0, 0);
	return;
    case MN_FUNC:
	TclTypeMDCompile(g, nd->args[0], d);
	if (nd->nargs == 2) {
	    TclTypeMDCompile(g, nd->args[1], d);
	    MDEmit(d, MD_F2, nd->fn, 0, -1);
	} else {
	    MDEmit(d, MD_F1, nd->fn, 0, 0);
	}
	return;
    default:
	TclTypeMDCompile(g, nd->a, d);
	TclTypeMDCompile(g, nd->b, d);
	MDEmit(d, nd->kind == MN_ADD ? MD_ADD : nd->kind == MN_SUB ? MD_SUB
		: nd->kind == MN_MUL ? MD_MUL : nd->kind == MN_DIV ? MD_DIV
		: MD_POW, 0, 0, -1);
	return;
    }
}

/*
 * 24/11 : le programme entier. Sur des entiers 64 bits, + - * et la
 * négation donnent exactement le résultat d'expr tant qu'ils ne débordent
 * pas ; un dépassement marque l'élément (expr en fait un grand entier).
 * Les constantes doivent être entières (un double rendrait le calcul
 * flottant).
 */
static int
MIType(const MProg *g, int i)
{
    const MNode *nd = &g->n[i];

    switch (nd->kind) {
    case MN_VAR:
	return 1;
    case MN_CONST:
	return !nd->k.isD;
    case MN_NEG: case MN_POS:
	return MIType(g, nd->a);
    case MN_ADD: case MN_SUB: case MN_MUL:
	return MIType(g, nd->a) && MIType(g, nd->b);
    default:
	return 0;
    }
}

static void
MICompile(const MProg *g, int i, MDProg *d)
{
    const MNode *nd = &g->n[i];

    switch (nd->kind) {
    case MN_VAR:
	MDEmit(d, MD_VAR, nd->slot, 0, 1);
	return;
    case MN_CONST:
	MDEmit(d, MD_CONST, 0, 0, 1);
	d->ops[d->nops - 1].w = nd->k.w;
	return;
    case MN_POS:
	MICompile(g, nd->a, d);
	return;
    case MN_NEG:
	MICompile(g, nd->a, d);
	MDEmit(d, MD_NEG, 0, 0, 0);
	return;
    default:
	MICompile(g, nd->a, d);
	MICompile(g, nd->b, d);
	MDEmit(d, nd->kind == MN_ADD ? MD_ADD : nd->kind == MN_SUB ? MD_SUB
		: MD_MUL, 0, 0, -1);
	return;
    }
}

/* une opération entière ; 0 si elle déborde */
static inline int
MIOp(int op, Tcl_WideInt x, Tcl_WideInt y, Tcl_WideInt *r)
{
#if defined(__GNUC__)
    switch (op) {
    case MD_ADD: return !__builtin_add_overflow(x, y, r);
    case MD_SUB: return !__builtin_sub_overflow(x, y, r);
    default: return !__builtin_mul_overflow(x, y, r);
    }
#else
    switch (op) {
    case MD_ADD:
	if ((y > 0 && x > WIDE_MAX - y) || (y < 0 && x < WIDE_MIN - y)) {
	    return 0;
	}
	*r = x + y;
	return 1;
    case MD_SUB:
	if ((y < 0 && x > WIDE_MAX + y) || (y > 0 && x < WIDE_MIN + y)) {
	    return 0;
	}
	*r = x - y;
	return 1;
    default:
	if (x != 0 && y != 0) {
	    Tcl_WideInt q = x * y;	/* (contrôlé par la division) */

	    if ((x == -1 && y == WIDE_MIN) || (y == -1 && x == WIDE_MIN)
		    || q / y != x) {
		return 0;
	    }
	    *r = q;
	    return 1;
	}
	*r = 0;
	return 1;
    }
#endif
}

/* 1 et *out ; 0 : l'élément passe par le chemin général (comme TclTypeMEval) */
static int
MDRun(const MDProg *d, const MNum *vars, double *out)
{
    double st[32];
    int sp = 0, k;

    for (k = 0; k < d->nops; k++) {
	const MDOp *o = &d->ops[k];
	double x, y, r;

	switch (o->op) {
	case MD_VAR:
	    st[sp++] = vars[o->arg].d;
	    continue;
	case MD_CONST:
	    st[sp++] = o->k;
	    continue;
	case MD_NEG:
	    st[sp - 1] = -st[sp - 1];
	    continue;
	case MD_F1:
	    x = st[sp - 1];
	    switch (o->arg) {
	    case MF_ABS: r = fabs(x); break;
	    case MF_SQRT: if (x < 0) return 0; r = sqrt(x); break;
	    case MF_SIN: r = sin(x); break;
	    case MF_COS: r = cos(x); break;
	    case MF_TAN: r = tan(x); break;
	    case MF_ASIN: r = asin(x); break;
	    case MF_ACOS: r = acos(x); break;
	    case MF_ATAN: r = atan(x); break;
	    case MF_SINH: r = sinh(x); break;
	    case MF_COSH: r = cosh(x); break;
	    case MF_TANH: r = tanh(x); break;
	    case MF_EXP: r = exp(x); break;
	    case MF_LOG: if (x <= 0) return 0; r = log(x); break;
	    case MF_LOG10: if (x <= 0) return 0; r = log10(x); break;
	    case MF_FLOOR: r = floor(x); break;
	    case MF_CEIL: r = ceil(x); break;
	    default: r = x; break;		/* double() */
	    }
	    break;
	case MD_F2:
	    y = st[--sp];
	    x = st[sp - 1];
	    switch (o->arg) {
	    case MF_POWF: r = pow(x, y); break;
	    case MF_ATAN2: r = atan2(x, y); break;
	    case MF_FMOD: if (y == 0.0) return 0; r = fmod(x, y); break;
	    default: r = hypot(x, y); break;
	    }
	    break;
	default:
	    y = st[--sp];
	    x = st[sp - 1];
	    switch (o->op) {
	    case MD_ADD: r = x + y; break;
	    case MD_SUB: r = x - y; break;
	    case MD_MUL: r = x * y; break;
	    case MD_DIV: if (y == 0.0) return 0; r = x / y; break;
	    default: r = pow(x, y); break;
	    }
	    break;
	}
	if (isnan(r) || isinf(r)) {
	    return 0;
	}
	st[sp - 1] = r;
    }
    *out = st[0];
    return 1;
}

/*
 * v18m : le programme flottant d'un corps de la voie complexe (affectations
 * et ; compris), sur des variables doubles : la même chose que MDRun, plus
 * v = E (MD_STORE) et ; (MD_POP). 0 : un résultat non fini, une division
 * par zéro... (comme TclTypeMEval).
 */
int
TclTypeMDXRun(const MDProg *d, double *vars)
{
    double st[32];
    int sp = 0, k;

    for (k = 0; k < d->nops; k++) {
	const MDOp *o = &d->ops[k];
	double x, y, r;

	switch (o->op) {
	case MD_VAR:
	    st[sp++] = vars[o->arg];
	    continue;
	case MD_CONST:
	    st[sp++] = o->k;
	    continue;
	case MD_NEG:
	    st[sp - 1] = -st[sp - 1];
	    continue;
	case MD_STORE:
	    vars[o->arg] = st[sp - 1];
	    continue;
	case MD_POP:
	    sp--;
	    continue;
	case MD_ADD:
	    y = st[--sp];
	    r = st[sp - 1] + y;
	    break;
	case MD_SUB:
	    y = st[--sp];
	    r = st[sp - 1] - y;
	    break;
	case MD_MUL:
	    y = st[--sp];
	    r = st[sp - 1] * y;
	    break;
	case MD_DIV:
	    y = st[--sp];
	    if (y == 0.0) {
		return 0;
	    }
	    r = st[sp - 1] / y;
	    break;
	case MD_POW:
	    y = st[--sp];
	    r = pow(st[sp - 1], y);
	    break;
	case MD_F1:
	    x = st[sp - 1];
	    switch (o->arg) {
	    case MF_ABS: r = fabs(x); break;
	    case MF_SQRT: if (x < 0) return 0; r = sqrt(x); break;
	    case MF_SIN: r = sin(x); break;
	    case MF_COS: r = cos(x); break;
	    case MF_TAN: r = tan(x); break;
	    case MF_ASIN: r = asin(x); break;
	    case MF_ACOS: r = acos(x); break;
	    case MF_ATAN: r = atan(x); break;
	    case MF_SINH: r = sinh(x); break;
	    case MF_COSH: r = cosh(x); break;
	    case MF_TANH: r = tanh(x); break;
	    case MF_EXP: r = exp(x); break;
	    case MF_LOG: if (x <= 0) return 0; r = log(x); break;
	    case MF_LOG10: if (x <= 0) return 0; r = log10(x); break;
	    case MF_FLOOR: r = floor(x); break;
	    case MF_CEIL: r = ceil(x); break;
	    default: r = x; break;		/* double() */
	    }
	    break;
	default:			/* MD_F2 */
	    y = st[--sp];
	    x = st[sp - 1];
	    switch (o->arg) {
	    case MF_POWF: r = pow(x, y); break;
	    case MF_ATAN2: r = atan2(x, y); break;
	    case MF_FMOD: if (y == 0.0) return 0; r = fmod(x, y); break;
	    default: r = hypot(x, y); break;
	    }
	    break;
	}
	if (isnan(r) || isinf(r)) {
	    return 0;
	}
	st[sp - 1] = r;
    }
    return 1;
}

/*
 * v18m : la voie complexe par blocs. Dans un corps flottant (TclTypeMDType == 1),
 * un sous-calcul qui ne lit aucune variable écrite par le corps (ni
 * affectation, ni séquence) ne dépend pas des éléments précédents : il se
 * calcule par blocs de MD_BLK éléments (TclTypeMDRunBlock, comme type map), dans
 * une colonne. Le reste du corps (le « résidu », où les variables écrites
 * passent d'un élément au suivant) lit ces colonnes comme des variables
 * de plus (slots nnames + h). Un résidu de la forme s = s op T (op : + - *)
 * se fait par une boucle directe.
 */

/* la taille du sous-arbre i s'il est calculable par blocs, sinon -1 */
static int
MHoistSize(const MProg *g, int i, const int *written)
{
    const MNode *nd = &g->n[i];
    int a, b, k, t;

    switch (nd->kind) {
    case MN_CONST:
	return 1;
    case MN_VAR:
	return written[nd->slot] ? -1 : 1;
    case MN_NEG: case MN_POS:
	a = MHoistSize(g, nd->a, written);
	return a < 0 ? -1 : a + 1;
    case MN_ADD: case MN_SUB: case MN_MUL: case MN_DIV: case MN_POW:
	a = MHoistSize(g, nd->a, written);
	b = MHoistSize(g, nd->b, written);
	return (a < 0 || b < 0) ? -1 : a + b + 1;
    case MN_FUNC:
	for (t = 1, k = 0; k < nd->nargs; k++) {
	    a = MHoistSize(g, nd->args[k], written);
	    if (a < 0) {
		return -1;
	    }
	    t += a;
	}
	return t;
    default:
	return -1;
    }
}

/* les sous-calculs à faire par blocs, de haut en bas : hmap[noeud] = h */
void
TclTypeMHoistFind(const MProg *g, int i, const int *written, int *hmap, int *nh,
	int max)
{
    const MNode *nd = &g->n[i];
    int k;

    if (*nh < max && MHoistSize(g, i, written) >= 2) {
	hmap[i] = (*nh)++;
	return;
    }
    switch (nd->kind) {
    case MN_NEG: case MN_POS: case MN_ASSIGN:
	TclTypeMHoistFind(g, nd->a, written, hmap, nh, max);
	return;
    case MN_ADD: case MN_SUB: case MN_MUL: case MN_DIV: case MN_POW:
    case MN_SEQ:
	TclTypeMHoistFind(g, nd->a, written, hmap, nh, max);
	TclTypeMHoistFind(g, nd->b, written, hmap, nh, max);
	return;
    case MN_FUNC:
	for (k = 0; k < nd->nargs; k++) {
	    TclTypeMHoistFind(g, nd->args[k], written, hmap, nh, max);
	}
	return;
    default:
	return;
    }
}

/* TclTypeMDCompile, les sous-calculs hmap[noeud] >= 0 lus comme la variable
 * base + h */
void
TclTypeMDCompileH(const MProg *g, int i, MDProg *d, const int *hmap, int base)
{
    const MNode *nd = &g->n[i];

    if (hmap[i] >= 0) {
	MDEmit(d, MD_VAR, base + hmap[i], 0, 1);
	return;
    }
    switch (nd->kind) {
    case MN_VAR:
	MDEmit(d, MD_VAR, nd->slot, 0, 1);
	return;
    case MN_CONST:
	MDEmit(d, MD_CONST, 0, nd->k.isD ? nd->k.d : (double) nd->k.w, 1);
	return;
    case MN_POS:
	TclTypeMDCompileH(g, nd->a, d, hmap, base);
	return;
    case MN_ASSIGN:
	TclTypeMDCompileH(g, nd->a, d, hmap, base);
	MDEmit(d, MD_STORE, nd->slot, 0, 0);
	return;
    case MN_SEQ:
	TclTypeMDCompileH(g, nd->a, d, hmap, base);
	MDEmit(d, MD_POP, 0, 0, -1);
	TclTypeMDCompileH(g, nd->b, d, hmap, base);
	return;
    case MN_NEG:
	TclTypeMDCompileH(g, nd->a, d, hmap, base);
	MDEmit(d, MD_NEG, 0, 0, 0);
	return;
    case MN_FUNC:
	TclTypeMDCompileH(g, nd->args[0], d, hmap, base);
	if (nd->nargs == 2) {
	    TclTypeMDCompileH(g, nd->args[1], d, hmap, base);
	    MDEmit(d, MD_F2, nd->fn, 0, -1);
	} else {
	    MDEmit(d, MD_F1, nd->fn, 0, 0);
	}
	return;
    default:
	TclTypeMDCompileH(g, nd->a, d, hmap, base);
	TclTypeMDCompileH(g, nd->b, d, hmap, base);
	MDEmit(d, nd->kind == MN_ADD ? MD_ADD : nd->kind == MN_SUB ? MD_SUB
		: nd->kind == MN_MUL ? MD_MUL : nd->kind == MN_DIV ? MD_DIV
		: MD_POW, 0, 0, -1);
	return;
    }
}

/* les boucles du bloc vectorisées (exactes : opérations IEEE élément par
 * élément, sans réassociation ni contraction) */
#if defined(__GNUC__) && !defined(__clang__)
#   define MD_VECTORIZE __attribute__((optimize("tree-vectorize", "fp-contract=off")))
#else
#   define MD_VECTORIZE
#endif

/* La somme de n cases d'entiers (8, 16, 32 bits), sur 64 bits. */
static Tcl_WideInt MD_VECTORIZE
MapCellSum(const unsigned char *p, size_t stride, int isU, int size,
	Tcl_Size n)
{
    Tcl_WideInt s = 0;
    Tcl_Size i;

    if (size == 1 && stride == 1) {
	if (isU) {
	    const uint8_t *q = p;
	    uint64_t u = 0;

	    for (i = 0; i < n; i++) {
		u += q[i];
	    }
	    return (Tcl_WideInt) u;
	} else {
	    const int8_t *q = (const int8_t *) p;

	    for (i = 0; i < n; i++) {
		s += q[i];
	    }
	    return s;
	}
    }
    for (i = 0; i < n; i++, p += stride) {
	switch (size) {
	case 1:
	    s += isU ? (Tcl_WideInt) *(const uint8_t *) p
		    : (Tcl_WideInt) *(const int8_t *) p;
	    break;
	case 2: {
	    uint16_t u;

	    memcpy(&u, p, 2);
	    s += isU ? (Tcl_WideInt) u : (Tcl_WideInt) (int16_t) u;
	    break;
	}
	default: {
	    uint32_t u;

	    memcpy(&u, p, 4);
	    s += isU ? (Tcl_WideInt) u : (Tcl_WideInt) (int32_t) u;
	    break;
	}
	}
    }
    return s;
}

typedef struct MDEnt {
    const double *p;		/* NULL : la constante k */
    double k;
    int pend;			/* sortie d'opération pas encore vérifiée */
} MDEnt;

static MD_VECTORIZE void
MDCheck(MDEnt *x, int nb, unsigned char *bad)
{
    int e;

    if (!x->pend) {
	return;
    }
    x->pend = 0;
    if (x->p == NULL) {
	if (!(fabs(x->k) <= DBL_MAX)) {
	    memset(bad, 1, nb);
	}
	return;
    }
    {
	const double *p = x->p;
	int any = 0;

	for (e = 0; e < nb; e++) {
	    any |= !(fabs(p[e]) <= DBL_MAX);
	}
	if (any) {
	    for (e = 0; e < nb; e++) {
		if (!(fabs(p[e]) <= DBL_MAX)) {
		    bad[e] = 1;
		}
	    }
	}
    }
}

static double
MDF1(int fn, double x)
{
    switch (fn) {
    case MF_ABS: return fabs(x);
    case MF_SQRT: return sqrt(x);
    case MF_SIN: return sin(x);
    case MF_COS: return cos(x);
    case MF_TAN: return tan(x);
    case MF_ASIN: return asin(x);
    case MF_ACOS: return acos(x);
    case MF_ATAN: return atan(x);
    case MF_SINH: return sinh(x);
    case MF_COSH: return cosh(x);
    case MF_TANH: return tanh(x);
    case MF_EXP: return exp(x);
    case MF_LOG: return log(x);
    case MF_LOG10: return log10(x);
    case MF_FLOOR: return floor(x);
    case MF_CEIL: return ceil(x);
    default: return x;
    }
}

static double
MDF2(int fn, double x, double y)
{
    switch (fn) {
    case MF_POWF: return pow(x, y);
    case MF_ATAN2: return atan2(x, y);
    case MF_FMOD: return fmod(x, y);
    default: return hypot(x, y);
    }
}

/* cols[s] : la colonne du bloc pour une variable de boucle, NULL pour une
 * variable lue une fois (vals[s].d) ; scratch : maxDepth * MD_BLK doubles ;
 * bad : déjà marqué pour les éléments à écarter (entrées) ; out : les
 * résultats */
MD_VECTORIZE void
TclTypeMDRunBlock(const MDProg *d, double *const *cols, const MNum *vals, int nb,
	double *scratch, unsigned char *bad, double *out)
{
    MDEnt st[32];
    int sp = 0, k, e;

    for (k = 0; k < d->nops; k++) {
	const MDOp *o = &d->ops[k];
	MDEnt *x, *y;
	double *dst;

	switch (o->op) {
	case MD_VAR:
	    st[sp].p = cols[o->arg];
	    st[sp].k = cols[o->arg] ? 0.0 : vals[o->arg].d;
	    st[sp++].pend = 0;
	    continue;
	case MD_CONST:
	    st[sp].p = NULL;
	    st[sp].k = o->k;
	    st[sp++].pend = 0;
	    continue;
	case MD_NEG:
	    x = &st[sp - 1];
	    if (x->p == NULL) {
		x->k = -x->k;
	    } else {
		const double *p = x->p;

		dst = scratch + (size_t) (sp - 1) * MD_BLK;
		for (e = 0; e < nb; e++) {
		    dst[e] = -p[e];
		}
		x->p = dst;
	    }
	    continue;
	case MD_F1:
	    x = &st[sp - 1];
	    MDCheck(x, nb, bad);
	    if (x->p == NULL) {
		x->k = MDF1(o->arg, x->k);
	    } else {
		const double *p = x->p;

		dst = scratch + (size_t) (sp - 1) * MD_BLK;
		switch (o->arg) {
		case MF_ABS:
		    for (e = 0; e < nb; e++) dst[e] = fabs(p[e]);
		    break;
		case MF_SQRT:
		    for (e = 0; e < nb; e++) dst[e] = sqrt(p[e]);
		    break;
		default:
		    for (e = 0; e < nb; e++) dst[e] = MDF1(o->arg, p[e]);
		    break;
		}
		x->p = dst;
	    }
	    x->pend = 1;
	    continue;
	default:
	    break;
	}

	/* binaires */
	y = &st[--sp];
	x = &st[sp - 1];
	if (o->op == MD_F2 || o->op == MD_DIV || o->op == MD_POW) {
	    MDCheck(x, nb, bad);
	    MDCheck(y, nb, bad);
	}
	dst = scratch + (size_t) (sp - 1) * MD_BLK;
	if (x->p == NULL && y->p == NULL) {
	    double a = x->k, b = y->k, r;

	    switch (o->op) {
	    case MD_ADD: r = a + b; break;
	    case MD_SUB: r = a - b; break;
	    case MD_MUL: r = a * b; break;
	    case MD_DIV: r = a / b; break;
	    case MD_POW: r = pow(a, b); break;
	    default: r = MDF2(o->arg, a, b); break;
	    }
	    x->k = r;
	} else {
	    const double *a = x->p, *b = y->p;
	    double ka = x->k, kb = y->k;

#define MD_LOOP(EXPR) \
	    if (a && b) { for (e = 0; e < nb; e++) { double xa = a[e], yb = b[e]; dst[e] = (EXPR); } } \
	    else if (a) { for (e = 0; e < nb; e++) { double xa = a[e], yb = kb; dst[e] = (EXPR); } } \
	    else { for (e = 0; e < nb; e++) { double xa = ka, yb = b[e]; dst[e] = (EXPR); } }
	    switch (o->op) {
	    case MD_ADD: MD_LOOP(xa + yb); break;
	    case MD_SUB: MD_LOOP(xa - yb); break;
	    case MD_MUL: MD_LOOP(xa * yb); break;
	    case MD_DIV: MD_LOOP(xa / yb); break;
	    case MD_POW: MD_LOOP(pow(xa, yb)); break;
	    default: {
		int fn = o->arg;

		MD_LOOP(MDF2(fn, xa, yb));
		break;
	    }
	    }
#undef MD_LOOP
	    x->p = dst;
	}
	x->pend = 1;
    }
    MDCheck(&st[0], nb, bad);
    if (st[0].p == NULL) {
	for (e = 0; e < nb; e++) {
	    out[e] = st[0].k;
	}
    } else if (st[0].p != out) {
	memcpy(out, st[0].p, nb * sizeof(double));
    }
}

/* le programme entier sur un bloc ; bad : déjà marqué (entrées), marqué
 * en plus pour un dépassement */
typedef struct MIEnt {
    const Tcl_WideInt *p;		/* NULL : la constante k */
    Tcl_WideInt k;
} MIEnt;

static void
MIRunBlock(const MDProg *d, Tcl_WideInt *const *cols, const MNum *vals,
	int nb, Tcl_WideInt *scratch, unsigned char *bad, Tcl_WideInt *out)
{
    MIEnt st[32];
    int sp = 0, k, e;

    for (k = 0; k < d->nops; k++) {
	const MDOp *o = &d->ops[k];
	MIEnt *x, *y;
	Tcl_WideInt *dst;

	switch (o->op) {
	case MD_VAR:
	    st[sp].p = cols[o->arg];
	    st[sp++].k = cols[o->arg] ? 0 : vals[o->arg].w;
	    continue;
	case MD_CONST:
	    st[sp].p = NULL;
	    st[sp++].k = o->w;
	    continue;
	case MD_NEG:
	    x = &st[sp - 1];
	    if (x->p == NULL) {
		if (x->k == WIDE_MIN) {
		    memset(bad, 1, nb);
		} else {
		    x->k = -x->k;
		}
	    } else {
		const Tcl_WideInt *p = x->p;

		dst = scratch + (size_t) (sp - 1) * MD_BLK;
		for (e = 0; e < nb; e++) {
		    if (p[e] == WIDE_MIN) {
			bad[e] = 1;
			dst[e] = 0;
		    } else {
			dst[e] = -p[e];
		    }
		}
		x->p = dst;
	    }
	    continue;
	default:
	    break;
	}
	y = &st[--sp];
	x = &st[sp - 1];
	dst = scratch + (size_t) (sp - 1) * MD_BLK;
	if (x->p == NULL && y->p == NULL) {
	    Tcl_WideInt r;

	    if (!MIOp(o->op, x->k, y->k, &r)) {
		memset(bad, 1, nb);
		r = 0;
	    }
	    x->k = r;
	    continue;
	}
	for (e = 0; e < nb; e++) {
	    Tcl_WideInt a = x->p ? x->p[e] : x->k, b = y->p ? y->p[e] : y->k, r;

	    if (!MIOp(o->op, a, b, &r)) {
		bad[e] = 1;
		r = 0;
	    }
	    dst[e] = r;
	}
	x->p = dst;
    }
    if (st[0].p == NULL) {
	for (e = 0; e < nb; e++) {
	    out[e] = st[0].k;
	}
    } else if (st[0].p != out) {
	memcpy(out, st[0].p, nb * sizeof(Tcl_WideInt));
    }
}

void
TclTypeMProgFree(MProg *g)
{
    int i;

    for (i = 0; i < g->nnames; i++) {
	Tcl_DecrRefCount(g->names[i]);
    }
    if (g->names) {
	Tcl_Free(g->names);
    }
    if (g->n) {
	Tcl_Free(g->n);
    }
    if (g->badText != NULL) {
	Tcl_DecrRefCount(g->badText);
    }
    if (g->rawConst != NULL) {
	Tcl_DecrRefCount(g->rawConst);
    }
}

/* un nombre simple (entier 64 bits ou flottant), contenu d'une valeur typée
 * compris */
int
TclTypeMNumOf(Tcl_Obj *o, MNum *out)
{
    void *ptr;
    int type;

    if (o == NULL) {
	return 0;
    }
    o = TCL_ANNOT_CONTENT(o);
    if (TclHasInternalRep(o, &tclDoubleType)) {
	out->isD = 1;
	out->d = o->internalRep.doubleValue;
	return !isnan(out->d);
    }
    if (TclHasInternalRep(o, &tclIntType)) {
	out->isD = 0;
	out->w = o->internalRep.wideValue;
	return 1;
    }
    if (Tcl_GetNumberFromObj(NULL, o, &ptr, &type) != TCL_OK) {
	return 0;
    }
    if (type == TCL_NUMBER_INT) {
	out->isD = 0;
	out->w = *(Tcl_WideInt *) ptr;
	return 1;
    }
    if (type == TCL_NUMBER_DOUBLE) {
	out->isD = 1;
	out->d = *(double *) ptr;
	return 1;
    }
    return 0;
}

/*
 * v17u : les prédicats de type, T((expression)). « $ » seul (suivi d'un
 * caractère qui ne commence pas un nom) désigne la valeur.
 *
 * PredRewrite rend le texte où chaque $ seul est remplacé par repl, hors
 * des chaînes "..." et des {...} (des littéraux pour expr).
 */
static Tcl_Obj *
PredRewrite(Tcl_Obj *pred, const char *repl, Tcl_Size rlen)
{
    Tcl_Size len, i;
    const char *p = Tcl_GetStringFromObj(pred, &len);
    Tcl_Obj *r = Tcl_NewObj();
    int dq = 0, br = 0;
    Tcl_Size from = 0;

    for (i = 0; i < len; i++) {
	char c = p[i];

	if (c == '\\') {
	    i++;
	    continue;
	}
	if (c == '"' && br == 0) {
	    dq = !dq;
	} else if (!dq && c == '{') {
	    br++;
	} else if (!dq && c == '}' && br > 0) {
	    br--;
	} else if (c == '$' && !dq && br == 0) {
	    char nc = (i + 1 < len) ? p[i + 1] : ' ';

	    if (!(isalnum(UCHAR(nc)) || nc == '_' || nc == ':' || nc == '{'
		    || nc == '(')) {
		Tcl_AppendToObj(r, p + from, i - from);
		Tcl_AppendToObj(r, repl, rlen);
		from = i + 1;
	    }
	}
    }
    Tcl_AppendToObj(r, p + from, len - from);
    return r;
}

typedef struct PredNum {
    MProg g;
    int root;
    Tcl_Obj **gnames;		/* __gK : la variable qualifiée lue (::max) */
    int ng;
} PredNum;

/* Les $::nom (hors chaînes et accolades) remplacés par $__gK : le
 * sous-ensemble numérique ne lit que des noms simples. */
static Tcl_Obj *
PredGlobals(Tcl_Obj *text, Tcl_Obj ***namesPtr, int *nPtr)
{
    Tcl_Size len, i, from = 0;
    const char *p = Tcl_GetStringFromObj(text, &len);
    Tcl_Obj *r = Tcl_NewObj();
    int dq = 0, br = 0;

    *namesPtr = NULL;
    *nPtr = 0;
    for (i = 0; i < len; i++) {
	char c = p[i];

	if (c == '\\') {
	    i++;
	    continue;
	}
	if (c == '"' && br == 0) {
	    dq = !dq;
	} else if (!dq && c == '{') {
	    br++;
	} else if (!dq && c == '}' && br > 0) {
	    br--;
	} else if (c == '$' && !dq && br == 0 && i + 2 < len
		&& p[i + 1] == ':' && p[i + 2] == ':') {
	    Tcl_Size j = i + 1;
	    char buf[32];

	    while (j < len && (isalnum(UCHAR(p[j])) || p[j] == '_'
		    || p[j] == ':')) {
		j++;
	    }
	    *namesPtr = (Tcl_Obj **) Tcl_Realloc(*namesPtr,
		    (*nPtr + 1) * sizeof(Tcl_Obj *));
	    (*namesPtr)[*nPtr] = Tcl_NewStringObj(p + i + 1, j - i - 1);
	    Tcl_IncrRefCount((*namesPtr)[*nPtr]);
	    snprintf(buf, sizeof(buf), "$__g%d", *nPtr);
	    (*nPtr)++;
	    Tcl_AppendToObj(r, p + from, i - from);
	    Tcl_AppendToObj(r, buf, -1);
	    from = j;
	    i = j - 1;
	}
    }
    Tcl_AppendToObj(r, p + from, len - from);
    return r;
}

void
TclTypePredProgFree(TclType *tp)
{
    if (tp->predProg != NULL && tp->predProg != (void *) 1) {
	PredNum *pn = (PredNum *) tp->predProg;
	int k;

	TclTypeMProgFree(&pn->g);
	for (k = 0; k < pn->ng; k++) {
	    Tcl_DecrRefCount(pn->gnames[k]);
	}
	if (pn->gnames != NULL) {
	    Tcl_Free(pn->gnames);
	}
	Tcl_Free(pn);
    }
    tp->predProg = NULL;
}

/* La forme numérique (le sous-ensemble de type map), ou NULL. */
static PredNum *
PredNumOf(const TclType *tp)
{
    TclType *mt = (TclType *) tp;

    if (mt->predProg == NULL) {
	Tcl_Obj *t0 = PredRewrite(tp->pred, "$__v", 4), *t;
	PredNum *pn = (PredNum *) Tcl_Alloc(sizeof(PredNum));
	int k, bad = 0;

	memset(pn, 0, sizeof(*pn));
	Tcl_IncrRefCount(t0);
	t = PredGlobals(t0, &pn->gnames, &pn->ng);
	Tcl_DecrRefCount(t0);
	Tcl_IncrRefCount(t);
	pn->root = TclTypeMParse(&pn->g, Tcl_GetString(t), 0);
	for (k = 0; k < pn->g.nnames; k++) {
	    const char *nm = Tcl_GetString(pn->g.names[k]);

	    if (strcmp(nm, "__v") != 0 && strncmp(nm, "__g", 3) != 0) {
		bad = 1;
	    }
	}
	if (bad || pn->g.bad || pn->root < 0 || pn->g.nnames > 8) {
	    TclTypeMProgFree(&pn->g);
	    for (k = 0; k < pn->ng; k++) {
		Tcl_DecrRefCount(pn->gnames[k]);
	    }
	    if (pn->gnames != NULL) {
		Tcl_Free(pn->gnames);
	    }
	    Tcl_Free(pn);
	    mt->predProg = (void *) 1;
	} else {
	    mt->predProg = pn;
	}
	Tcl_DecrRefCount(t);
    }
    return (mt->predProg == (void *) 1) ? NULL : (PredNum *) mt->predProg;
}

/* --------------------------------------------------------------------
 * Le profil d'un type (v18m)
 *
 *	Un type ne change jamais : pas de redéfinition, pas de référence en
 *	avant (seule l'auto-référence est permise, et le type est complet à
 *	la fin de sa propre déclaration). Ce qu'il affirme se calcule donc
 *	une fois : à la déclaration pour un type nommé, à la première
 *	demande pour un type anonyme. Rien n'est jamais invalidé.
 * -------------------------------------------------------------------- */

/* un cycle atteignable depuis tp (par dessous, éléments, clés, champs) */
static int
ProfileCycle(const TclType *tp, const TclType **stack, int depth)
{
    Tcl_Size i;
    int k;

    if (tp == NULL) {
	return 0;
    }
    for (k = 0; k < depth; k++) {
	if (stack[k] == tp) {
	    return 1;
	}
    }
    if (depth >= 64) {
	return 1;
    }
    stack[depth] = tp;
    if ((tp->under != tp && ProfileCycle(tp->under, stack, depth + 1))
	    || ProfileCycle(tp->elem, stack, depth + 1)
	    || ProfileCycle(tp->key, stack, depth + 1)) {
	return 1;
    }
    for (i = 0; i < tp->nfields; i++) {
	if (ProfileCycle(tp->fields[i].type, stack, depth + 1)) {
	    return 1;
	}
    }
    return 0;
}

/* les feuilles à plat d'un type comme élément ; -1 : pas de cases */
static int
ProfileLeaves(TclType *tp)
{
    return tp == NULL ? -1 : TclCompactLeafCount(tp);
}

/*
 * Les arêtes récursives de root : les chemins de root vers root (par
 * champs, variantes, éléments de liste, valeurs de dict). Un cycle qui ne
 * repasse pas par root n'est pas suivi.
 */
typedef struct EdgeAcc {
    TclTypeEdge *v;
    int n, cap;
} EdgeAcc;

static void
EdgeWalk(TclType *root, TclType *cur, TclTypeEdgeStep *path, int depth,
	const TclType **stack, EdgeAcc *acc)
{
    Tcl_Size i;
    int k;

    if (cur == NULL) {
	return;
    }
    if (depth > 0 && cur == root) {
	TclTypeEdge *e;

	if (acc->n == acc->cap) {
	    acc->cap = acc->cap ? 2 * acc->cap : 4;
	    acc->v = (TclTypeEdge *) Tcl_Realloc(acc->v,
		    acc->cap * sizeof(TclTypeEdge));
	}
	e = &acc->v[acc->n++];
	e->n = depth;
	e->ncoll = 0;
	e->step = (TclTypeEdgeStep *) Tcl_Alloc(depth * sizeof(TclTypeEdgeStep));
	memcpy(e->step, path, depth * sizeof(TclTypeEdgeStep));
	for (k = 0; k < depth; k++) {
	    e->ncoll += (path[k].kind == TCLTE_COLL);
	}
	return;
    }
    for (k = 0; k < depth; k++) {
	if (stack[k] == cur) {
	    return;		/* un autre cycle */
	}
    }
    if (depth >= 16) {
	return;
    }
    stack[depth] = cur;
    switch (cur->kind) {
    case TCLT_PRODUCT:
    case TCLT_SUM:
	for (i = 0; i < cur->nfields; i++) {
	    if (cur->fields[i].type == NULL) {
		continue;
	    }
	    path[depth].kind = (cur->kind == TCLT_SUM) ? TCLTE_VARIANT
		    : TCLTE_FIELD;
	    path[depth].idx = i;
	    path[depth].name = cur->fields[i].name;
	    path[depth].in = cur;
	    EdgeWalk(root, cur->fields[i].type, path, depth + 1, stack, acc);
	}
	break;
    case TCLT_LIST:
    case TCLT_DICT:
	path[depth].kind = TCLTE_COLL;
	path[depth].idx = -1;
	path[depth].name = NULL;
	path[depth].in = cur;
	EdgeWalk(root, cur->elem, path, depth + 1, stack, acc);
	break;
    default:
	break;
    }
}

const TclTypeProfile *
TclTypeProfileOf(TclType *tp)
{
    TclTypeProfile *pr;
    const TclType *stack[64];
    const TclType *t;
    int depth, allNum = 1;

    if (tp == NULL) {
	return NULL;
    }
    if (tp->profile != NULL) {
	return tp->profile;
    }
    pr = (TclTypeProfile *) Tcl_Alloc(sizeof(TclTypeProfile));
    memset(pr, 0, sizeof(*pr));
    pr->nleaves = -1;
    tp->profile = pr;		/* avant les appels : l'auto-référence */

    if (tp->kind == TCLT_INT) {
	pr->flags |= TCLTP_INT;
    } else if (tp->kind == TCLT_DOUBLE) {
	pr->flags |= TCLTP_DOUBLE;
    }
    if (TclTypeSimpleNumeric(tp)) {
	pr->flags |= TCLTP_NUMERIC;
    }
    if (ProfileCycle(tp, stack, 0)) {
	TclTypeEdgeStep path[17];
	const TclType *wstack[17];
	EdgeAcc acc = {NULL, 0, 0};

	pr->flags |= TCLTP_RECURSIVE;
	EdgeWalk(tp, tp, path, 0, wstack, &acc);
	pr->nedges = acc.n;
	pr->edges = acc.v;
    }
    if (TclTypeBareElem(tp)) {
	pr->flags |= TCLTP_BARE;
    }
    /* les prédicats, de ce type et de ceux qu'il restreint */
    for (t = tp, depth = 0; t != NULL && depth < 16; depth++) {
	if (t->pred != NULL) {
	    PredNum *pn = PredNumOf(t);

	    pr->flags |= TCLTP_PRED;
	    if (pn == NULL) {
		allNum = 0;
	    } else if (pn->ng > 0) {
		pr->flags |= TCLTP_PRED_GLOBALS;
	    }
	}
	if (t->predBase != NULL && t->predBase != t) {
	    t = t->predBase;
	} else if (t->nominal && t->under != NULL && t->under != t) {
	    t = t->under;
	} else {
	    break;
	}
    }
    if ((pr->flags & TCLTP_PRED) && allNum) {
	pr->flags |= TCLTP_PRED_NUMERIC;
    }

    /* les cases, comme élément */
    if (!(pr->flags & TCLTP_RECURSIVE)) {
	int m = TclCompactLeafCount(tp);

	if (m >= 0) {
	    int *fl = (int *) Tcl_Alloc((++m) * sizeof(int));
	    int k;

	    pr->off = (size_t *) Tcl_Alloc(m * sizeof(size_t));
	    pr->size = (int *) Tcl_Alloc(m * sizeof(int));
	    pr->isFloat = (unsigned char *) Tcl_Alloc(m);
	    pr->nleaves = TclCompactFlat(tp, &pr->stride, m, pr->off,
		    pr->size, fl);
	    for (k = 0; k < pr->nleaves; k++) {
		pr->isFloat[k] = (unsigned char) fl[k];
	    }
	    Tcl_Free(fl);
	    if (pr->nleaves >= 0) {
		pr->flags |= TCLTP_CELLS;
	    }
	}
    }
    if (tp->compactWanted || (tp->kind == TCLT_LIST && tp->elem != NULL
	    && tp->elem->compactWanted)) {
	pr->flags |= TCLTP_WANTCELLS;
    }
    if (tp->kind == TCLT_LIST && tp->arity >= 0 && !tp->lenRange) {
	pr->flags |= TCLTP_FIXEDLEN;
    }

    /* les champs d'un produit : rang et nombre de feuilles */
    if (tp->kind == TCLT_PRODUCT && tp->nfields > 0) {
	Tcl_Size i;
	int leaf = 0, scal = 1, same = 1;

	pr->nfields = tp->nfields;
	pr->fieldLeaf = (int *) Tcl_Alloc(tp->nfields * sizeof(int));
	pr->fieldLeaves = (int *) Tcl_Alloc(tp->nfields * sizeof(int));
	for (i = 0; i < tp->nfields; i++) {
	    TclType *ft = tp->fields[i].type;
	    int nl = (pr->flags & TCLTP_RECURSIVE) ? -1 : ProfileLeaves(ft);

	    pr->fieldLeaves[i] = nl;
	    pr->fieldLeaf[i] = (leaf >= 0 && nl >= 0) ? leaf : -1;
	    leaf = (leaf >= 0 && nl >= 0) ? leaf + nl : -1;
	    if (nl != 1) {
		scal = 0;
	    }
	    if (ft != tp->fields[0].type) {
		same = 0;
	    }
	}
	if (scal) {
	    pr->flags |= TCLTP_FIELDS_SCALAR;
	}
	if (same) {
	    pr->flags |= TCLTP_FIELDS_SAME;
	}
    }
    return pr;
}

void
TclTypeProfileFree(TclType *tp)
{
    TclTypeProfile *pr = tp->profile;

    if (pr == NULL) {
	return;
    }
    if (pr->off != NULL) {
	Tcl_Free(pr->off);
	Tcl_Free(pr->size);
	Tcl_Free(pr->isFloat);
    }
    if (pr->fieldLeaf != NULL) {
	Tcl_Free(pr->fieldLeaf);
	Tcl_Free(pr->fieldLeaves);
    }
    if (pr->edges != NULL) {
	int e;

	for (e = 0; e < pr->nedges; e++) {
	    Tcl_Free(pr->edges[e].step);
	}
	Tcl_Free(pr->edges);
    }
    Tcl_Free(pr);
    tp->profile = NULL;
}

static Tcl_Obj *
ProfileName(const TclType *tp)
{
    return Tcl_NewStringObj(tp != NULL && tp->name != NULL ? tp->name : "?",
	    -1);
}

static const char *
ProfileKind(const TclType *tp)
{
    switch (tp->kind) {
    case TCLT_INT:	return "int";
    case TCLT_DOUBLE:	return "double";
    case TCLT_STRING:	return "string";
    case TCLT_LIST:	return "list";
    case TCLT_DICT:	return "dict";
    case TCLT_PRODUCT:	return "product";
    case TCLT_SUM:	return "sum";
    case TCLT_VAR:	return "var";
    default:		return "other";
    }
}

/* ::tcl::unsupported::typeprofile TYPE (v18m) */
int
TclTypeProfileObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    TclType *tp;
    const TclTypeProfile *pr;
    Tcl_Obj *d, *l;
    const TclType *t;
    Tcl_Size len, i;
    const char *s;
    int depth;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "type");
	return TCL_ERROR;
    }
    s = Tcl_GetStringFromObj(objv[1], &len);
    if ((tp = TclTypeParse(interp, s, len)) == NULL) {
	return TCL_ERROR;
    }
    pr = TclTypeProfileOf(tp);
    d = Tcl_NewDictObj();
    TclDictPut(NULL, d, "kind", Tcl_NewStringObj(ProfileKind(tp), -1));
    if (tp->nominal) {
	TclDictPut(NULL, d, "nominal", Tcl_NewBooleanObj(1));
	if (tp->under != NULL && tp->under != tp) {
	    TclDictPut(NULL, d, "under", ProfileName(tp->under));
	}
    }
    if (tp->formOf != NULL) {
	TclDictPut(NULL, d, "formOf", ProfileName(tp->formOf));
    }
    if (pr->flags & (TCLTP_INT | TCLTP_DOUBLE)) {
	TclDictPut(NULL, d, "numeric", Tcl_NewStringObj(
		(pr->flags & TCLTP_NUMERIC) ? "simple" : "refined", -1));
    }
    if (pr->flags & TCLTP_PRED) {
	l = Tcl_NewListObj(0, NULL);
	for (t = tp, depth = 0; t != NULL && depth < 16; depth++) {
	    if (t->pred != NULL) {
		PredNum *pn = PredNumOf(t);
		Tcl_Obj *e = Tcl_NewListObj(0, NULL), *g;
		int k;

		Tcl_ListObjAppendElement(NULL, e, t->pred);
		Tcl_ListObjAppendElement(NULL, e, Tcl_NewStringObj(
			pn != NULL ? "numeric" : "script", -1));
		g = Tcl_NewListObj(0, NULL);
		for (k = 0; pn != NULL && k < pn->ng; k++) {
		    Tcl_ListObjAppendElement(NULL, g, pn->gnames[k]);
		}
		Tcl_ListObjAppendElement(NULL, e, g);
		Tcl_ListObjAppendElement(NULL, l, e);
	    }
	    if (t->predBase != NULL && t->predBase != t) {
		t = t->predBase;
	    } else if (t->nominal && t->under != NULL && t->under != t) {
		t = t->under;
	    } else {
		break;
	    }
	}
	TclDictPut(NULL, d, "predicates", l);
	TclDictPut(NULL, d, "predicate", Tcl_NewStringObj(
		(pr->flags & TCLTP_PRED_NUMERIC) ? ((pr->flags
		& TCLTP_PRED_GLOBALS) ? "numeric, reads globals" : "numeric")
		: "script", -1));
    }
    TclDictPut(NULL, d, "loop", Tcl_NewStringObj((pr->flags & TCLTP_BARE)
	    ? "bare" : "typed", -1));
    TclDictPut(NULL, d, "recursive", Tcl_NewBooleanObj(
	    (pr->flags & TCLTP_RECURSIVE) != 0));
    if (pr->nedges > 0) {
	int e, k;

	l = Tcl_NewListObj(0, NULL);
	for (e = 0; e < pr->nedges; e++) {
	    Tcl_Obj *et = Tcl_NewObj();

	    for (k = 0; k < pr->edges[e].n; k++) {
		const TclTypeEdgeStep *st = &pr->edges[e].step[k];

		if (k > 0) {
		    Tcl_AppendToObj(et, ".", 1);
		}
		if (st->kind == TCLTE_COLL) {
		    Tcl_AppendToObj(et, "*", 1);
		} else if (st->name != NULL) {
		    Tcl_AppendObjToObj(et, st->name);
		} else {
		    Tcl_AppendPrintfToObj(et, "%" TCL_SIZE_MODIFIER "d", st->idx);
		}
	    }
	    Tcl_ListObjAppendElement(NULL, l, et);
	}
	TclDictPut(NULL, d, "edges", l);
    }
    if (pr->flags & TCLTP_CELLS) {
	l = Tcl_NewListObj(0, NULL);
	for (i = 0; i < pr->nleaves; i++) {
	    Tcl_ListObjAppendElement(NULL, l, Tcl_ObjPrintf("%d %s(%d)",
		    (int) pr->off[i], pr->isFloat[i] ? "double" : "int",
		    pr->size[i] * 8));
	}
	TclDictPut(NULL, d, "cells", Tcl_ObjPrintf("stride %d leaves %d",
		(int) pr->stride, pr->nleaves));
	TclDictPut(NULL, d, "leaves", l);
    } else {
	TclDictPut(NULL, d, "cells", Tcl_NewStringObj("none", -1));
    }
    if (tp->kind == TCLT_LIST) {
	const TclTypeProfile *ep = TclTypeProfileOf(tp->elem);

	TclDictPut(NULL, d, "elem", ProfileName(tp->elem));
	if (pr->flags & TCLTP_FIXEDLEN) {
	    TclDictPut(NULL, d, "length", Tcl_NewWideIntObj(tp->arity));
	} else if (tp->lenRange) {
	    TclDictPut(NULL, d, "length", tp->lenMax < 0
		    ? Tcl_ObjPrintf("%" TCL_SIZE_MODIFIER "d:Inf", tp->lenMin)
		    : Tcl_ObjPrintf("%" TCL_SIZE_MODIFIER "d:%"
		    TCL_SIZE_MODIFIER "d", tp->lenMin, tp->lenMax));
	}
	TclDictPut(NULL, d, "storage", Tcl_NewStringObj(
		(pr->flags & TCLTP_WANTCELLS) ? "cells"
		: (ep->flags & TCLTP_CELLS) ? "objects (cells possible)"
		: "objects", -1));
	TclDictPut(NULL, d, "elemLoop", Tcl_NewStringObj(
		(ep->flags & TCLTP_BARE) ? "bare" : "typed", -1));
    } else if (pr->flags & TCLTP_WANTCELLS) {
	TclDictPut(NULL, d, "storage", Tcl_NewStringObj("cells", -1));
    }
    if (tp->kind == TCLT_PRODUCT && pr->nfields > 0) {
	l = Tcl_NewListObj(0, NULL);
	for (i = 0; i < pr->nfields; i++) {
	    Tcl_Obj *f = Tcl_NewListObj(0, NULL);
	    int lf = pr->fieldLeaf[i];

	    Tcl_ListObjAppendElement(NULL, f, tp->fields[i].name != NULL
		    ? tp->fields[i].name : Tcl_NewObj());
	    Tcl_ListObjAppendElement(NULL, f, ProfileName(tp->fields[i].type));
	    if (lf >= 0 && pr->nleaves > 0 && lf < pr->nleaves) {
		Tcl_ListObjAppendElement(NULL, f, Tcl_ObjPrintf(
			"leaf %d leaves %d offset %d", lf, pr->fieldLeaves[i],
			(int) pr->off[lf]));
	    } else {
		Tcl_ListObjAppendElement(NULL, f, Tcl_NewStringObj(
			"no cells", -1));
	    }
	    Tcl_ListObjAppendElement(NULL, l, f);
	}
	TclDictPut(NULL, d, "fields", l);
	TclDictPut(NULL, d, "fieldsScalar", Tcl_NewBooleanObj(
		(pr->flags & TCLTP_FIELDS_SCALAR) != 0));
	TclDictPut(NULL, d, "fieldsSame", Tcl_NewBooleanObj(
		(pr->flags & TCLTP_FIELDS_SAME) != 0));
    }
    if (tp->family != NULL) {
	TclDictPut(NULL, d, "family", tp->familyArgs != NULL
		? tp->familyArgs : Tcl_NewObj());
    }
    Tcl_SetObjResult(interp, d);
    return TCL_OK;
}

/* Les valeurs des variables de la forme numérique : la valeur, et les
 * variables qualifiées lues à l'instant ; 0 si l'une n'est pas un nombre. */
static int
PredVars(Tcl_Interp *pi, const PredNum *pn, Tcl_Obj *value, MNum *vars)
{
    int k;

    for (k = 0; k < pn->g.nnames; k++) {
	const char *nm = Tcl_GetString(pn->g.names[k]);
	Tcl_Obj *v;

	if (nm[2] == 'v') {
	    v = value;
	} else {
	    int gi = atoi(nm + 3);

	    if (gi < 0 || gi >= pn->ng) {
		return 0;
	    }
	    v = Tcl_ObjGetVar2(pi, pn->gnames[gi], NULL, 0);
	}
	if (v == NULL || !TclTypeMNumOf(v, &vars[k])) {
	    return 0;
	}
    }
    return 1;
}

/* La valeur, en littéral d'expr : "..." où chaque caractère spécial est
 * précédé d'une barre oblique inverse. */
static void
PredQuote(Tcl_DString *ds, Tcl_Obj *value)
{
    Tcl_Size len, i;
    const char *v = Tcl_GetStringFromObj(value, &len);

    Tcl_DStringAppend(ds, "\"", 1);
    for (i = 0; i < len; i++) {
	switch (v[i]) {
	case '\\': case '"': case '$': case '[': case ']': case '{': case '}':
	    Tcl_DStringAppend(ds, "\\", 1);
	    Tcl_DStringAppend(ds, v + i, 1);
	    break;
	case '\n':
	    Tcl_DStringAppend(ds, "\\n", 2);
	    break;
	default:
	    Tcl_DStringAppend(ds, v + i, 1);
	}
    }
    Tcl_DStringAppend(ds, "\"", 1);
}

/*
 * Vérifie le prédicat de tp sur value (son contenu). Évalué dans
 * l'interpréteur du type, son résultat et son état d'erreur gardés ; une
 * erreur de l'expression vaut refus (le message la cite).
 */
static Tcl_ThreadDataKey predTrustKey;

/* v17u : une valeur qui a déjà le visa (déjà de ce type) n'est pas
 * revérifiée pendant qu'on la recopie : TclTypePredTrust(+1) ... (-1). */
void
TclTypePredTrust(int delta)
{
    int *tr = (int *) Tcl_GetThreadData(&predTrustKey, sizeof(int));

    *tr += delta;
}

int
TclTypePredCheck(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value)
{
    Tcl_Interp *pi = tp->predInterp;
    PredNum *pn;
    MNum vars[8], out;
    int ok = 0, rc;
    Tcl_Obj *why = NULL;

    if (pi == NULL || (tp->owner != NULL && tp->owner->dead)) {
	return TCL_OK;			/* l'interpréteur n'est plus */
    }
    if (*(int *) Tcl_GetThreadData(&predTrustKey, sizeof(int)) > 0) {
	return TCL_OK;			/* le visa : déjà de ce type */
    }
    value = TCL_ANNOT_CONTENT(value);
    if ((pn = PredNumOf(tp)) != NULL && PredVars(pi, pn, value, vars)
	    && TclTypeMEval(&pn->g, pn->root, vars, &out)
	    && !(out.isD && isnan(out.d))) {
	ok = out.isD ? (out.d != 0.0) : (out.w != 0);
    } else {
	/* la valeur en littéral, à la place de $ */
	Tcl_DString lit;
	Tcl_Obj *t;
	Tcl_InterpState st;
	int b = 0;

	Tcl_DStringInit(&lit);
	PredQuote(&lit, value);
	t = PredRewrite(tp->pred, Tcl_DStringValue(&lit),
		Tcl_DStringLength(&lit));
	Tcl_DStringFree(&lit);
	Tcl_IncrRefCount(t);
	st = Tcl_SaveInterpState(pi, TCL_OK);
	rc = Tcl_ExprBooleanObj(pi, t, &b);
	if (rc != TCL_OK) {
	    why = Tcl_DuplicateObj(Tcl_GetObjResult(pi));
	    Tcl_IncrRefCount(why);
	}
	Tcl_RestoreInterpState(pi, st);
	Tcl_DecrRefCount(t);
	ok = (rc == TCL_OK && b);
    }
    if (ok) {
	return TCL_OK;
    }
    if (interp != NULL) {
	if (why != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("value \"%s\" is not of type %s: "
		    "its predicate %s fails: %s", Tcl_GetString(value),
		    tp->name, Tcl_GetString(tp->pred), Tcl_GetString(why)));
	} else {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("value \"%s\" is not of type %s: "
		    "%s is false", Tcl_GetString(value), tp->name,
		    Tcl_GetString(tp->pred)));
	}
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "PRED", (char *) NULL);
    }
    if (why != NULL) {
	Tcl_DecrRefCount(why);
    }
    return TCL_ERROR;
}

static Tcl_Obj *
MListContent(Tcl_Obj *o)
{
    Tcl_Obj *c = NULL;

    if (TclAnnotInfo(o, &c, NULL, NULL, NULL) == 1 && c != NULL) {
	return c;
    }
    return o;
}

static int TypeMapCore(Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[], const MapFold *fold);
int
TclTypeDefForms(Tcl_Interp *interp, TypeData *d, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *av[4], *words, *nameObj, **wv;
    TclObjVec keep = {NULL, 0, 0};
    TclType *base, *form;
    Tcl_Size k, nw, j;
    Tcl_HashEntry *h;
    Tcl_DString qd;
    int rc;

    if (strchr(Tcl_GetString(objv[2]), '(') != NULL) {
	ERR(interp, "OPTION", "type def: forms are not yet possible for a "
		"type family (%s)", Tcl_GetString(objv[2]));
	return TCL_ERROR;
    }
    /* chaque forme : des options de disposition, et un nom */
    for (k = 4; k < objc; k++) {
	int layout = 0;

	TclTypeLocalWords(objv[k], &words, &nameObj, &keep);
	Tcl_IncrRefCount(words);
	Tcl_ListObjGetElements(NULL, words, &nw, &wv);
	for (j = 0; j < nw; j++) {
	    if (strcmp(Tcl_GetString(wv[j]), "-compact") == 0) {
		layout = 1;
	    } else {
		ERR(interp, "OPTION", "type def: a form takes only layout "
			"options ({-compact}), not {%s}", Tcl_GetString(wv[j]));
		Tcl_DecrRefCount(words);
		TclVecFree(&keep);
		return TCL_ERROR;
	    }
	}
	Tcl_DecrRefCount(words);
	if (!layout) {
	    ERR(interp, "OPTION", "type def: the form %s must say its layout, "
		    "as {-compact}%s", Tcl_GetString(nameObj),
		    Tcl_GetString(nameObj));
	    TclVecFree(&keep);
	    return TCL_ERROR;
	}
    }
    TclVecFree(&keep);
    av[0] = objv[0];
    av[1] = objv[1];
    av[2] = objv[2];
    av[3] = objv[3];
    rc = TclTypeObjCmd(d, interp, 4, av);
    if (rc != TCL_OK) {
	return rc;
    }
    {
	/* le nom de base, sans ses options */
	Tcl_Obj *bn;

	TclTypeLocalWords(objv[2], &words, &bn, &keep);
	Tcl_IncrRefCount(words);
	rc = TclTypesQualify(interp, d, Tcl_GetString(bn), &qd);
	Tcl_DecrRefCount(words);
	TclVecFree(&keep);
	if (rc != TCL_OK) {
	    return TCL_ERROR;
	}
    }
    h = Tcl_FindHashEntry(&d->names, Tcl_DStringValue(&qd));
    Tcl_DStringFree(&qd);
    base = (h != NULL) ? (TclType *) Tcl_GetHashValue(h) : NULL;
    if (base == NULL) {
	ERR(interp, "OPTION", "type def: %s was not defined",
		Tcl_GetString(objv[2]));
	return TCL_ERROR;
    }
    for (k = 4; k < objc; k++) {
	Tcl_Obj *fn;

	av[2] = objv[k];
	rc = TclTypeObjCmd(d, interp, 4, av);
	if (rc != TCL_OK) {
	    /* tout ou rien : la base et les formes déjà faites sont retirées */
	    Tcl_Size kk;

	    for (kk = 2; kk < k; kk = (kk == 2) ? 4 : kk + 1) {
		Tcl_Obj *nn;

		TclTypeLocalWords(objv[kk], &words, &nn, &keep);
		Tcl_IncrRefCount(words);
		if (TclTypesQualify(interp, d, Tcl_GetString(nn), &qd)
			== TCL_OK) {
		    h = Tcl_FindHashEntry(&d->names, Tcl_DStringValue(&qd));
		    if (h != NULL) {
			Tcl_DeleteHashEntry(h);
			d->gen++;
		    }
		    Tcl_DStringFree(&qd);
		}
		Tcl_DecrRefCount(words);
		TclVecFree(&keep);
	    }
	    return rc;
	}
	TclTypeLocalWords(objv[k], &words, &fn, &keep);
	Tcl_IncrRefCount(words);
	rc = TclTypesQualify(interp, d, Tcl_GetString(fn), &qd);
	Tcl_DecrRefCount(words);
	TclVecFree(&keep);
	if (rc != TCL_OK) {
	    return TCL_ERROR;
	}
	h = Tcl_FindHashEntry(&d->names, Tcl_DStringValue(&qd));
	Tcl_DStringFree(&qd);
	form = (h != NULL) ? (TclType *) Tcl_GetHashValue(h) : NULL;
	if (form != NULL) {
	    form->formOf = base;
	}
    }
    Tcl_ResetResult(interp);
    return TCL_OK;
}

static int
TypeMapSum(Tcl_Interp *interp, Tcl_Obj *list)
{
    Tcl_Obj *c = MListContent(list), **ev;
    Tcl_Size n, i, cn;
    const unsigned char *data;
    size_t stride;
    int ckind, csize;
    MNum acc, x;

    if (TclCompactScalarInfo(c, &cn, &data, &stride, &ckind, &csize)
	    && ckind == 2 && csize == 8) {
	double d = 0.0;

	for (i = 0; i < cn; i++) {
	    double e;

	    memcpy(&e, data + (size_t) i * stride, 8);
	    d = (i == 0) ? e : d + e;
	}
	if (cn > 0 && !isnan(d) && !isinf(d)) {
	    Tcl_SetObjResult(interp, Tcl_NewDoubleObj(d));
	    return TCL_OK;
	}
    } else if (TclCompactScalarInfo(c, &cn, &data, &stride, &ckind, &csize)
	    && ckind == 0 && csize == 8 && cn > 0) {
	/* 24/11 : des entiers en cases, sans un objet par élément ; un
	 * dépassement : le cas général (un grand entier) */
	Tcl_WideInt w = 0, e;
	int ok = 1;

	for (i = 0; i < cn && ok; i++) {
	    memcpy(&e, data + (size_t) i * stride, 8);
	    if (i == 0) {
		w = e;
	    } else {
		ok = MIOp(MD_ADD, w, e, &w);
	    }
	}
	if (ok) {
	    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(w));
	    return TCL_OK;
	}
    } else if (Tcl_ListObjGetElements(NULL, c, &n, &ev) == TCL_OK) {
	int ok = 1;

	acc.isD = 0;
	acc.w = 0;
	for (i = 0; i < n && ok; i++) {
	    if (!TclTypeMNumOf(ev[i], &x)) {
		ok = 0;
	    } else if (i == 0) {
		acc = x;
	    } else if (!acc.isD && !x.isD) {
		ok = !__builtin_add_overflow(acc.w, x.w, &acc.w);
	    } else if ((!acc.isD && (acc.w > M_EXACT || acc.w < -M_EXACT))
		    || (!x.isD && (x.w > M_EXACT || x.w < -M_EXACT))) {
		ok = 0;
	    } else {
		acc.d = MD(acc) + MD(x);
		acc.isD = 1;
		ok = !isnan(acc.d) && !isinf(acc.d);
	    }
	}
	if (ok) {
	    Tcl_SetObjResult(interp, acc.isD ? Tcl_NewDoubleObj(acc.d)
		    : Tcl_NewWideIntObj(acc.w));
	    return TCL_OK;
	}
    }
    {
	/* le cas général : ::tcl::mathop::+ {*}$list */
	Tcl_Obj *cmd = Tcl_NewStringObj("::tcl::mathop::+", -1);
	int rc;

	Tcl_IncrRefCount(cmd);
	if (Tcl_ListObjGetElements(interp, c, &n, &ev) != TCL_OK) {
	    Tcl_DecrRefCount(cmd);
	    return TCL_ERROR;
	}
	{
	    Tcl_Obj **av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
		    * (size_t) (n + 1));

	    av[0] = cmd;
	    memcpy(av + 1, ev, sizeof(Tcl_Obj *) * (size_t) n);
	    for (i = 1; i <= n; i++) {
		Tcl_IncrRefCount(av[i]);
	    }
	    rc = Tcl_EvalObjv(interp, n + 1, av, 0);
	    for (i = 1; i <= n; i++) {
		Tcl_DecrRefCount(av[i]);
	    }
	    Tcl_Free(av);
	}
	Tcl_DecrRefCount(cmd);
	return rc;
    }
}

/* type map -min / -max : comme ::tcl::mathfunc::min / max sur la liste
 * (le premier en cas d'égalité) ; en C pour des doubles en cases ou des
 * nombres simples, sinon par la fonction elle-même. */
static int
TypeMapMinMax(Tcl_Interp *interp, Tcl_Obj *list, int isMax)
{
    Tcl_Obj *c = MListContent(list), **ev;
    Tcl_Size n, i, cn;
    const unsigned char *data;
    size_t stride;
    int ckind, csize;
    MNum best, x;

    if (TclCompactScalarInfo(c, &cn, &data, &stride, &ckind, &csize)
	    && ckind == 2 && csize == 8 && cn > 0) {
	double d, e;

	memcpy(&d, data, 8);
	for (i = 1; i < cn; i++) {
	    memcpy(&e, data + (size_t) i * stride, 8);
	    if (isMax ? e > d : e < d) {
		d = e;
	    }
	}
	if (!isnan(d)) {
	    Tcl_SetObjResult(interp, Tcl_NewDoubleObj(d));
	    return TCL_OK;
	}
    } else if (TclCompactScalarInfo(c, &cn, &data, &stride, &ckind, &csize)
	    && ckind == 0 && csize == 8 && cn > 0) {
	/* des entiers de 64 bits en cases */
	Tcl_WideInt w, e;

	memcpy(&w, data, 8);
	for (i = 1; i < cn; i++) {
	    memcpy(&e, data + (size_t) i * stride, 8);
	    if (isMax ? e > w : e < w) {
		w = e;
	    }
	}
	Tcl_SetObjResult(interp, Tcl_NewWideIntObj(w));
	return TCL_OK;
    } else if (Tcl_ListObjGetElements(NULL, c, &n, &ev) == TCL_OK && n > 0) {
	int ok = TclTypeMNumOf(ev[0], &best);

	for (i = 1; i < n && ok; i++) {
	    int cmp;

	    ok = TclTypeMNumOf(ev[i], &x);
	    if (ok) {
		cmp = MCmp(x, best);
		if (cmp == 2) {
		    ok = 0;
		} else if (isMax ? cmp > 0 : cmp < 0) {
		    best = x;
		}
	    }
	}
	if (ok) {
	    Tcl_SetObjResult(interp, best.isD ? Tcl_NewDoubleObj(best.d)
		    : Tcl_NewWideIntObj(best.w));
	    return TCL_OK;
	}
    }
    {
	Tcl_Obj *cmd = Tcl_NewStringObj(isMax ? "::tcl::mathfunc::max"
		: "::tcl::mathfunc::min", -1), **av;
	int rc;

	if (Tcl_ListObjGetElements(interp, c, &n, &ev) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(cmd);
	av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) (n + 1));
	av[0] = cmd;
	memcpy(av + 1, ev, sizeof(Tcl_Obj *) * (size_t) n);
	for (i = 1; i <= n; i++) {
	    Tcl_IncrRefCount(av[i]);
	}
	rc = Tcl_EvalObjv(interp, n + 1, av, 0);
	for (i = 1; i <= n; i++) {
	    Tcl_DecrRefCount(av[i]);
	}
	Tcl_Free(av);
	Tcl_DecrRefCount(cmd);
	return rc;
    }
}

/*
 * 24/11 : type map typé.
 *
 *   type map ?-sum|-min|-max? {{double}x; {double}y} $cols ... {T}{(e1, e2)}
 *
 * Une signature d'entrée en produit : ses champs sont les variables, et
 * chaque colonne est vérifiée (ou convertie) une fois à l'entrée, comme un
 * argument de procédure. Un corps annoté donne le type de ce qu'il rend à
 * chaque élément : un scalaire (une colonne), un produit écrit en ligne
 * (une colonne par champ, le tuple du corps les remplit dans l'ordre), ou
 * un produit nommé (une liste de ces produits). Un corps vide annoté
 * projette par les noms. Sans annotation nulle part : type map comme avant.
 */

/* une signature typée ? (une annotation ou un ;) */
static int
MapSpecTyped(Tcl_Obj *spec)
{
    Tcl_Size len;
    const char *s = Tcl_GetStringFromObj(spec, &len);

    const char *e;
    int depth = 0;

    while (len > 0 && isspace(UCHAR(*s))) {
	s++;
	len--;
    }
    if (len == 0) {
	return 0;
    }
    if (memchr(s, ';', len) != NULL) {
	return 1;
    }
    if (*s != '{') {
	return 0;
    }
    /* {T}nom : l'accolade fermante collée à un nom ; {x} {y}, une liste de
     * noms, reste une liste de noms */
    for (e = s; e < s + len; e++) {
	if (*e == '{') {
	    depth++;
	} else if (*e == '}' && --depth == 0) {
	    break;
	}
    }
    return e + 1 < s + len && !isspace(UCHAR(e[1]));
}

/* le corps annoté : son type (résolu) et son texte ; 0 si pas annoté */
static int
MapBodyType(Tcl_Interp *interp, Tcl_Obj *body, TclType **tpPtr,
	Tcl_Obj **contentPtr, int *inlinePtr, int *errPtr)
{
    Tcl_Obj *content = NULL, *raw = NULL;
    TclType *tp = NULL;
    int st = TclAnnotInfo(body, &content, &tp, NULL, &raw);
    const char *name;

    *errPtr = 0;
    if (st == 0) {
	return 0;
    }
    if (st == 2) {
	if (raw == NULL) {
	    return 0;
	}
	name = Tcl_GetString(raw);
	tp = TclTypeParse(interp, name, (Tcl_Size) strlen(name));
	if (tp == NULL) {
	    *errPtr = 1;
	    return 1;
	}
    } else {
	name = tp->name;
    }
    while (isspace(UCHAR(*name))) {
	name++;
    }
    *tpPtr = tp;
    *contentPtr = content;
    *inlinePtr = (tp->kind == TCLT_PRODUCT
	    && (*name == '{' || strchr(name, ';') != NULL));
    return 1;
}

/* (e1, e2, ...) au premier niveau : les composantes, chacune entre
 * parenthèses ; NULL si le corps n'a pas cette forme */
static Tcl_Obj *
MapTupleSplit(const char *s, Tcl_Size len)
{
    const char *e = s + len, *p, *start;
    int depth = 0, quote = 0;
    Tcl_Obj *parts;

    while (s < e && isspace(UCHAR(*s))) {
	s++;
    }
    while (e > s && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (e - s < 2 || *s != '(' || e[-1] != ')') {
	return NULL;
    }
    /* la parenthèse ouvrante doit fermer à la fin */
    for (p = s; p < e; p++) {
	if (quote) {
	    if (*p == '\\' && p + 1 < e) {
		p++;
	    } else if (*p == '"') {
		quote = 0;
	    }
	    continue;
	}
	if (*p == '\\' && p + 1 < e) {
	    p++;
	} else if (*p == '"') {
	    quote = 1;
	} else if (*p == '(' || *p == '[' || *p == '{') {
	    depth++;
	} else if (*p == ')' || *p == ']' || *p == '}') {
	    if (--depth == 0 && p != e - 1) {
		return NULL;
	    }
	}
    }
    if (depth != 0 || quote) {
	return NULL;
    }
    parts = Tcl_NewListObj(0, NULL);
    depth = 0;
    start = s + 1;
    for (p = s + 1; p < e - 1; p++) {
	if (quote) {
	    if (*p == '\\' && p + 1 < e) {
		p++;
	    } else if (*p == '"') {
		quote = 0;
	    }
	    continue;
	}
	if (*p == '\\' && p + 1 < e) {
	    p++;
	} else if (*p == '"') {
	    quote = 1;
	} else if (*p == '(' || *p == '[' || *p == '{') {
	    depth++;
	} else if (*p == ')' || *p == ']' || *p == '}') {
	    depth--;
	} else if (*p == ',' && depth == 0) {
	    Tcl_ListObjAppendElement(NULL, parts,
		    Tcl_ObjPrintf("(%.*s)", (int) (p - start), start));
	    start = p + 1;
	}
    }
    Tcl_ListObjAppendElement(NULL, parts,
	    Tcl_ObjPrintf("(%.*s)", (int) (e - 1 - start), start));
    return parts;
}

/* une colonne rangée dans list.T : telle quelle si elle y est déjà */
static Tcl_Obj *
MapColumnAs(Tcl_Interp *interp, TclType *et, Tcl_Obj *col, const char *what)
{
    TclType *lt = TclTypeListOf(interp, et), *at = NULL;
    Tcl_Obj *c, *res;

    if (lt == NULL) {
	return NULL;
    }
    if (TclAnnotInfo(col, NULL, &at, NULL, NULL) == 1 && at != NULL
	    && (at == lt || TclTypeEnters(lt, at))) {
	return col;
    }
    c = TclTypedConform(interp, lt, col);
    if (c == NULL) {
	Tcl_Obj *m = Tcl_ObjPrintf("type map: %s: %s", what,
		Tcl_GetString(Tcl_GetObjResult(interp)));

	Tcl_SetObjResult(interp, m);
	return NULL;
    }
    Tcl_IncrRefCount(c);
    res = TclNewAnnotated(interp, lt, -1, c);
    Tcl_DecrRefCount(c);
    return res;
}

typedef struct MapRepTsd {
    MapRep *rep;
    int depth;
} MapRepTsd;
static Tcl_ThreadDataKey mapRepKey;

/* le relevé de l'appel en cours, s'il en tient un (pas celui d'un appel
 * imbriqué, par expr par exemple) */
static MapRep *
CurRep(void)
{
    MapRepTsd *t = (MapRepTsd *) Tcl_GetThreadData(&mapRepKey,
	    sizeof(MapRepTsd));

    return (t->rep != NULL && t->rep->depth == t->depth) ? t->rep : NULL;
}

static void
RepSetObj(Tcl_Obj **slot, Tcl_Obj *o)
{
    if (o != NULL) {
	Tcl_IncrRefCount(o);
    }
    if (*slot != NULL) {
	Tcl_DecrRefCount(*slot);
    }
    *slot = o;
}

/* pourquoi (la première raison seulement : la plus proche de la cause) */
static void
RepWhy(MapRep *r, Tcl_Obj *why)
{
    if (r != NULL && r->why == NULL) {
	RepSetObj(&r->why, why);
    } else {
	Tcl_IncrRefCount(why);
	Tcl_DecrRefCount(why);
    }
}

/* la description de la composante en cours (ou du corps entier) */
static void
RepBody(MapRep *r, Tcl_Obj *desc)
{
    Tcl_Size n, c = (r->comp < 0) ? 0 : r->comp;

    if (r->body == NULL) {
	RepSetObj(&r->body, Tcl_NewListObj(0, NULL));
    }
    if (Tcl_IsShared(r->body)) {
	RepSetObj(&r->body, Tcl_DuplicateObj(r->body));
    }
    Tcl_ListObjLength(NULL, r->body, &n);
    while (n <= c) {
	Tcl_ListObjAppendElement(NULL, r->body, Tcl_NewObj());
	n++;
    }
    Tcl_ListObjReplace(NULL, r->body, c, 1, 1, &desc);
}

/* « not vectorizable near "…" » : la première partie hors du sous-ensemble,
 * sous forme canonique (v18n) */
static Tcl_Obj *
RepNotCompiled(Tcl_Interp *interp, const MProg *g)
{
    Tcl_Obj *tx, *r;
    Tcl_Size l;
    const char *s;

    if (g->badText == NULL) {
	return Tcl_NewStringObj("expr: typed operations are off", -1);
    }
    tx = TclTypeSHTreeText(interp, g->badText, 0);
    Tcl_IncrRefCount(tx);
    s = Tcl_GetStringFromObj(tx, &l);
    r = Tcl_ObjPrintf("expr: not vectorizable near \"%.32s%s\"", s,
	    l > 32 ? "..." : "");
    Tcl_DecrRefCount(tx);
    return r;
}

void
TclTypeMapRepFree(MapRep *r)
{
    RepSetObj(&r->inputs, NULL);
    RepSetObj(&r->body, NULL);
    RepSetObj(&r->why, NULL);
    RepSetObj(&r->write, NULL);
}

/*
 * La sorte de vectorisation : simple (d'un seul pli : éléments
 * indépendants ou cumul associatif, par blocs), complexe (pli par pli :
 * l'état d'un tour dépend du précédent, élément par élément), ou aucune
 * (tout par expr).
 */
static const char *
MapRepVecKind(const MapRep *r)
{
    if (r->pass != NULL && strcmp(r->pass, "script") == 0) {
	return "complex";
    }
    return (r->blocks > 0 || r->elementwise > 0) ? "simple" : "no";
}

/* le relevé en dictionnaire */
static Tcl_Obj *
MapRepDict(const MapRep *r)
{
    Tcl_Obj *d = Tcl_NewDictObj();

#define RD_PUT(k, v) Tcl_DictObjPut(NULL, d, Tcl_NewStringObj(k, -1), (v))
    RD_PUT("elements", Tcl_NewWideIntObj(r->elements));
    RD_PUT("inputs", r->inputs ? r->inputs : Tcl_NewObj());
    RD_PUT("body", r->body ? r->body : Tcl_NewObj());
    RD_PUT("pass", Tcl_NewStringObj(r->pass ? r->pass : "none", -1));
    RD_PUT("vectorized", Tcl_NewStringObj(MapRepVecKind(r), -1));
    RD_PUT("blocks", Tcl_NewWideIntObj(r->blocks));
    RD_PUT("elementwise", Tcl_NewWideIntObj(r->elementwise));
    RD_PUT("expr", Tcl_NewWideIntObj(r->expr));
    if (r->write != NULL) {
	RD_PUT("write", r->write);
    }
    RD_PUT("why", r->why ? r->why : Tcl_NewObj());
#undef RD_PUT
    return d;
}

/* le genre d'une colonne d'entrée */
static Tcl_Obj *
RepInputKind(const unsigned char *cdata, int ckind, int csize, size_t cstride,
	Tcl_Size estride, int isView)
{
    if (cdata != NULL) {
	return Tcl_ObjPrintf("cells %s(%d) stride %d", ckind == 2 ? "double"
		: ckind == 1 ? "int u" : "int s", csize * 8, (int) cstride);
    }
    if (isView) {
	return Tcl_ObjPrintf("objects view stride %d", (int) estride);
    }
    return Tcl_NewStringObj("objects", -1);
}

/* des relevés globaux en marche (dans un interpréteur au moins) : sans
 * eux, l'entrée ne cherche même pas la donnée de l'interpréteur */
int tclTypeMapLogAny = 0;

static void
MapLogDelete(void *cd, TCL_UNUSED(Tcl_Interp *))
{
    MapLog *l = (MapLog *) cd;

    if (l->on) {
	tclTypeMapLogAny--;
    }
    if (l->d != NULL) {
	Tcl_DecrRefCount(l->d);
    }
    Tcl_Free(l);
}

static MapLog *
GetMapLog(Tcl_Interp *interp)
{
    MapLog *l = (MapLog *) Tcl_GetAssocData(interp, "tclMapReport", NULL);

    if (l == NULL) {
	l = (MapLog *) Tcl_Alloc(sizeof(MapLog));
	l->on = 0;
	l->d = Tcl_NewDictObj();
	Tcl_IncrRefCount(l->d);
	Tcl_SetAssocData(interp, "tclMapReport", MapLogDelete, l);
    }
    return l;
}

/* la valeur d'une clé (NULL si absente) */
static Tcl_Obj *
MapDictGet(Tcl_Obj *d, const char *key)
{
    Tcl_Obj *k = Tcl_NewStringObj(key, -1), *v = NULL;

    Tcl_IncrRefCount(k);
    if (Tcl_DictObjGet(NULL, d, k, &v) != TCL_OK) {
	v = NULL;
    }
    Tcl_DecrRefCount(k);
    return v;
}

/* le lieu de l'appel en cours (le cadre de la commande appelante) */
static Tcl_Obj *
MapLogWhere(Tcl_Interp *interp)
{
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
    Tcl_Obj *where = NULL, *fr;

    if (Tcl_EvalEx(interp, "::info frame [expr {[::info frame] - 1}]", -1,
	    TCL_EVAL_GLOBAL) == TCL_OK) {
	Tcl_Obj *proc = NULL, *file = NULL, *line = NULL, *cmd = NULL;

	fr = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(fr);
	proc = MapDictGet(fr, "proc");
	file = MapDictGet(fr, "file");
	line = MapDictGet(fr, "line");
	cmd = MapDictGet(fr, "cmd");
	if (file != NULL && line != NULL) {
	    where = Tcl_ObjPrintf("%s:%s", Tcl_GetString(file),
		    Tcl_GetString(line));
	    if (proc != NULL) {
		Tcl_AppendPrintfToObj(where, " (%s)", Tcl_GetString(proc));
	    }
	} else if (proc != NULL && line != NULL) {
	    where = Tcl_ObjPrintf("%s line %s", Tcl_GetString(proc),
		    Tcl_GetString(line));
	} else if (cmd != NULL) {
	    const char *c = Tcl_GetString(cmd);

	    where = Tcl_ObjPrintf("%.60s%s", c, strlen(c) > 60 ? "..." : "");
	}
	Tcl_DecrRefCount(fr);
    }
    Tcl_RestoreInterpState(interp, st);
    return where ? where : Tcl_NewStringObj("?", -1);
}

static void
MapLogIncr(Tcl_Obj *d, const char *key, Tcl_WideInt by)
{
    Tcl_Obj *k = Tcl_NewStringObj(key, -1), *v;
    Tcl_WideInt w = 0;

    Tcl_IncrRefCount(k);
    if (Tcl_DictObjGet(NULL, d, k, &v) == TCL_OK && v != NULL) {
	Tcl_GetWideIntFromObj(NULL, v, &w);
    }
    Tcl_DictObjPut(NULL, d, k, Tcl_NewWideIntObj(w + by));
    Tcl_DecrRefCount(k);
}

/* un appel de plus au lieu de l'appel : what (type map, foreach, lmap) */
void
TclTypeMapLogAdd(Tcl_Interp *interp, MapLog *l, const char *what, const MapRep *r,
	const char *declined)
{
    Tcl_Obj *where = MapLogWhere(interp), *e, *k, *v;

    Tcl_IncrRefCount(where);
    if (Tcl_IsShared(l->d)) {
	Tcl_DecrRefCount(l->d);
	l->d = Tcl_DuplicateObj(l->d);
	Tcl_IncrRefCount(l->d);
    }
    if (Tcl_DictObjGet(NULL, l->d, where, &e) != TCL_OK || e == NULL) {
	e = Tcl_NewDictObj();
	Tcl_DictObjPut(NULL, e, Tcl_NewStringObj("command", -1),
		Tcl_NewStringObj(what, -1));
    } else {
	e = Tcl_DuplicateObj(e);
    }
    MapLogIncr(e, "calls", 1);
    if (declined != NULL) {
	k = Tcl_ObjPrintf("declined: %s", declined);
	Tcl_IncrRefCount(k);
	MapLogIncr(e, Tcl_GetString(k), 1);
	Tcl_DecrRefCount(k);
    } else if (r != NULL) {
	Tcl_Obj *pk = Tcl_ObjPrintf("pass %s", r->pass ? r->pass : "none");

	Tcl_IncrRefCount(pk);
	MapLogIncr(e, Tcl_GetString(pk), 1);
	Tcl_DecrRefCount(pk);
	if (r->prog != NULL) {
	    pk = Tcl_ObjPrintf("program %s", r->prog);
	    Tcl_IncrRefCount(pk);
	    MapLogIncr(e, Tcl_GetString(pk), 1);
	    Tcl_DecrRefCount(pk);
	}
	pk = Tcl_ObjPrintf("vectorized %s", MapRepVecKind(r));
	Tcl_IncrRefCount(pk);
	MapLogIncr(e, Tcl_GetString(pk), 1);
	Tcl_DecrRefCount(pk);
	MapLogIncr(e, "elements", r->elements);
	MapLogIncr(e, "blocks", r->blocks);
	MapLogIncr(e, "elementwise", r->elementwise);
	MapLogIncr(e, "expr", r->expr);
	if (r->write != NULL) {
	    Tcl_Obj *wk = Tcl_ObjPrintf("write %s", Tcl_GetString(r->write));

	    Tcl_IncrRefCount(wk);
	    MapLogIncr(e, Tcl_GetString(wk), 1);
	    Tcl_DecrRefCount(wk);
	}
	k = Tcl_NewStringObj("body", -1);
	if (r->body != NULL && (Tcl_DictObjGet(NULL, e, k, &v) != TCL_OK
		|| v == NULL)) {
	    Tcl_DictObjPut(NULL, e, k, r->body);
	} else {
	    TclDiscard(k);
	}
	if (r->why != NULL) {
	    /* la première raison vue à ce lieu */
	    k = Tcl_NewStringObj("why", -1);
	    if (Tcl_DictObjGet(NULL, e, k, &v) != TCL_OK || v == NULL) {
		Tcl_DictObjPut(NULL, e, k, r->why);
	    } else {
		TclDiscard(k);
	    }
	}
    }
    Tcl_DictObjPut(NULL, l->d, where, e);
    Tcl_DecrRefCount(where);
}

/* l'entrée d'un appel de l'utilisateur ; want : un relevé demandé */
MapLog *
TclTypeMapRepEnter(Tcl_Interp *interp, MapRep *r, MapRep **savePtr, int want)
{
    MapRepTsd *t = (MapRepTsd *) Tcl_GetThreadData(&mapRepKey,
	    sizeof(MapRepTsd));
    MapLog *l = tclTypeMapLogAny ? (MapLog *) Tcl_GetAssocData(interp,
	    "tclMapReport", NULL) : NULL;

    t->depth++;
    *savePtr = t->rep;
    if (want || (l != NULL && l->on)) {
	memset(r, 0, sizeof(MapRep));
	r->depth = t->depth;
	r->comp = -1;
	t->rep = r;
    }
    return (l != NULL && l->on) ? l : NULL;
}

void
TclTypeMapRepLeave(MapRep *save)
{
    MapRepTsd *t = (MapRepTsd *) Tcl_GetThreadData(&mapRepKey,
	    sizeof(MapRepTsd));

    t->depth--;
    t->rep = save;
}

static int TypeMapCmd(Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);

/*
 * type map ?-report varName? ... : l'appel de l'utilisateur. Le relevé est
 * rangé dans varName même si la commande échoue (il dit alors où).
 */
int
TclTypeMapUser(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    MapRep rep, *save;
    MapLog *l;
    Tcl_Obj *repVar = NULL, **av = (Tcl_Obj **) objv;
    Tcl_Size ac = objc;
    int rc;

    if (objc > 2 && strcmp(Tcl_GetString(objv[2]), "-report") == 0) {
	if (objc < 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "-report varName ?-in target|"
		    "-sum|-min|-max|-fold {name init}? varList list ?varList "
		    "list ...? {(expression)}");
	    return TCL_ERROR;
	}
	repVar = objv[3];
	av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) objc);
	av[0] = objv[0];
	av[1] = objv[1];
	memcpy(av + 2, objv + 4, sizeof(Tcl_Obj *) * (size_t) (objc - 4));
	ac = objc - 2;
    }
    l = TclTypeMapRepEnter(interp, &rep, &save, repVar != NULL);
    if (repVar == NULL && l == NULL) {
	rc = TypeMapCmd(interp, ac, av);
	TclTypeMapRepLeave(save);
	return rc;
    }
    rc = TypeMapCmd(interp, ac, av);
    TclTypeMapRepLeave(save);
    if (rc != TCL_OK && rep.why == NULL) {
	RepSetObj(&rep.why, Tcl_ObjPrintf("error: %s",
		Tcl_GetString(Tcl_GetObjResult(interp))));
    }
    if (l != NULL) {
	TclTypeMapLogAdd(interp, l, "type map", &rep, NULL);
    }
    if (repVar != NULL) {
	Tcl_Obj *d = MapRepDict(&rep);

	Tcl_IncrRefCount(d);
	if (rc == TCL_OK) {
	    Tcl_Obj *res = Tcl_GetObjResult(interp);

	    Tcl_IncrRefCount(res);
	    if (Tcl_ObjSetVar2(interp, repVar, NULL, d, TCL_LEAVE_ERR_MSG)
		    == NULL) {
		rc = TCL_ERROR;
	    } else {
		Tcl_SetObjResult(interp, res);
	    }
	    Tcl_DecrRefCount(res);
	} else {
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, rc);

	    Tcl_ObjSetVar2(interp, repVar, NULL, d, 0);
	    rc = Tcl_RestoreInterpState(interp, st);
	}
	Tcl_DecrRefCount(d);
	Tcl_Free(av);
    }
    TclTypeMapRepFree(&rep);
    return rc;
}

/* ::tcl::unsupported::mapreport on|off|clear|get */
int
TclTypeMapReportObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    static const char *const opts[] = {"on", "off", "clear", "get", NULL};
    int idx;
    MapLog *l;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "on|off|clear|get");
	return TCL_ERROR;
    }
    if (Tcl_GetIndexFromObj(interp, objv[1], opts, "option", 0, &idx)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    l = GetMapLog(interp);
    switch (idx) {
    case 0:
	tclTypeMapLogAny += !l->on;
	l->on = 1;
	break;
    case 1:
	tclTypeMapLogAny -= l->on;
	l->on = 0;
	break;
    case 2:
	Tcl_DecrRefCount(l->d);
	l->d = Tcl_NewDictObj();
	Tcl_IncrRefCount(l->d);
	break;
    default:
	Tcl_SetObjResult(interp, l->d);
	break;
    }
    return TCL_OK;
}

static int MapTupleFast(Tcl_Interp *interp, Tcl_Size ac,
	Tcl_Obj *const av[], Tcl_Obj *const parts[], Tcl_Size K,
	Tcl_Obj **outCols, Tcl_Obj *sinkName, const char *sinkPath);
static int TypeMapPlain(Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);

static int
TypeMapTyped(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[],
	int optc)
{
    Tcl_Obj **av = NULL, *names = NULL, *keep = NULL, *body = objv[objc - 1];
    Tcl_Obj *content = NULL, *parts = NULL, *res = NULL, *cols = NULL;
    TclType *outT = NULL;
    Tcl_Size k, j, nf, K = 1, ac;
    int inl = 0, err = 0, annotated, rc = TCL_ERROR;

    annotated = MapBodyType(interp, body, &outT, &content, &inl, &err);
    if (err) {
	return TCL_ERROR;
    }
    keep = Tcl_NewListObj(0, NULL);	/* les objets faits ici */
    Tcl_IncrRefCount(keep);
    names = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(names);
    av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) (objc + 1));
    av[0] = objv[0];
    av[1] = objv[1];
    ac = 2;
    for (k = 0; k < optc; k++) {
	av[ac++] = objv[2 + k];
    }
    /* les entrées */
    for (k = 2 + optc; k < objc - 1; k += 2) {
	Tcl_Obj *spec = objv[k], *data = objv[k + 1];

	if (!MapSpecTyped(spec)) {
	    Tcl_Obj **vv;
	    Tcl_Size nv;

	    if (Tcl_ListObjGetElements(interp, spec, &nv, &vv) != TCL_OK) {
		goto done;
	    }
	    for (j = 0; j < nv; j++) {
		Tcl_ListObjAppendElement(NULL, names, vv[j]);
	    }
	    av[ac++] = spec;
	    av[ac++] = data;
	} else {
	    const char *st = Tcl_GetString(spec);
	    TclType *pt = TclTypeParse(interp, st, (Tcl_Size) strlen(st));
	    Tcl_Obj *vl, *dl, **cv = NULL;
	    Tcl_Size nc = 1;

	    if (pt == NULL) {
		goto done;
	    }
	    if (pt->kind != TCLT_PRODUCT || pt->nfields < 1) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map: \"%s\" "
			"is not a list of typed variables ({T}a; {T}b ...)",
			st));
		goto done;
	    }
	    nf = pt->nfields;
	    if (nf > 1) {
		if (Tcl_ListObjGetElements(interp, MListContent(data), &nc,
			&cv) != TCL_OK) {
		    goto done;
		}
		if (nc != nf) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map: {%s} "
			    "needs a list of %" TCL_SIZE_MODIFIER "d columns, "
			    "not %" TCL_SIZE_MODIFIER "d", st, nf, nc));
		    goto done;
		}
	    }
	    vl = Tcl_NewListObj(0, NULL);
	    dl = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, keep, vl);
	    Tcl_ListObjAppendElement(NULL, keep, dl);
	    for (j = 0; j < nf; j++) {
		Tcl_Obj *fname = pt->fields[j].name, *c;
		char what[200];

		if (fname == NULL) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map: "
			    "every variable of {%s} needs a name", st));
		    goto done;
		}
		snprintf(what, sizeof(what), "column \"%s\"",
			Tcl_GetString(fname));
		c = MapColumnAs(interp, pt->fields[j].type,
			(nf > 1) ? cv[j] : data, what);
		if (c == NULL) {
		    goto done;
		}
		Tcl_ListObjAppendElement(NULL, vl, fname);
		Tcl_ListObjAppendElement(NULL, dl, c);
		Tcl_ListObjAppendElement(NULL, names, fname);
	    }
	    av[ac++] = vl;
	    if (nf == 1) {
		Tcl_Obj *one;

		Tcl_ListObjIndex(NULL, dl, 0, &one);
		av[ac++] = one;
	    } else {
		av[ac++] = dl;
	    }
	}
    }
    /* le corps */
    if (!annotated) {
	av[ac++] = body;
	rc = TypeMapPlain(interp, ac, av);
	goto done;
    }
    if (outT->kind == TCLT_PRODUCT) {
	K = outT->nfields;
    }
    if (Tcl_GetCharLength(content) == 0) {
	/* la projection : les champs de la sortie, par leurs noms */
	Tcl_Obj *b = Tcl_NewStringObj("(", 1);

	Tcl_ListObjAppendElement(NULL, keep, b);
	if (outT->kind != TCLT_PRODUCT) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj("type map: an empty "
		    "body projects onto a product: {{T}a; {T}b}{}", -1));
	    goto done;
	}
	for (j = 0; j < K; j++) {
	    Tcl_Obj *fn = outT->fields[j].name, **nv;
	    Tcl_Size nn, q;
	    int found = 0;

	    Tcl_ListObjGetElements(NULL, names, &nn, &nv);
	    for (q = 0; fn != NULL && q < nn; q++) {
		found |= (strcmp(Tcl_GetString(nv[q]), Tcl_GetString(fn)) == 0);
	    }
	    if (!found) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map: projection: "
			"no input variable \"%s\"",
			fn ? Tcl_GetString(fn) : "?"));
		goto done;
	    }
	    Tcl_AppendPrintfToObj(b, "%s$%s", j ? ", " : "", Tcl_GetString(fn));
	}
	Tcl_AppendToObj(b, ")", 1);
	content = b;
    }
    if (K == 1 && !(outT->kind == TCLT_PRODUCT)) {
	/* un scalaire : une colonne de T (ou, avec -sum..., un T) */
	Tcl_Obj *r;

	av[ac++] = content;
	if (TypeMapPlain(interp, ac, av) != TCL_OK) {
	    goto done;
	}
	r = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(r);
	Tcl_ResetResult(interp);
	if (optc) {
	    Tcl_Obj *c = TclTypedConform(interp, outT, r);

	    if (c == NULL) {
		Tcl_DecrRefCount(r);
		goto done;
	    }
	    Tcl_IncrRefCount(c);
	    res = TclNewAnnotated(interp, outT, -1, c);
	    Tcl_DecrRefCount(c);
	} else {
	    res = MapColumnAs(interp, outT, r, "result");
	}
	if (res == NULL) {
	    Tcl_DecrRefCount(r);
	    goto done;
	}
	Tcl_IncrRefCount(res);		/* (peut être r lui-même) */
	Tcl_DecrRefCount(r);
	Tcl_SetObjResult(interp, res);
	Tcl_DecrRefCount(res);
	res = NULL;
	rc = TCL_OK;
	goto done;
    }
    /* un produit : K colonnes */
    if (optc) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map: %s needs a "
		"scalar result, not a product", Tcl_GetString(objv[2])));
	goto done;
    }
    cols = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(cols);
    parts = MapTupleSplit(Tcl_GetString(content), Tcl_GetCharLength(content)
	    ? (Tcl_Size) strlen(Tcl_GetString(content)) : 0);
    if (parts != NULL) {
	Tcl_Obj **pv;
	Tcl_Size np;

	Tcl_IncrRefCount(parts);
	Tcl_ListObjGetElements(NULL, parts, &np, &pv);
	Tcl_Obj *fo[64];

	if (np == K && K <= 64
		&& MapTupleFast(interp, ac, av, pv, K, fo, NULL, NULL)) {
	    /* v17x : les K composantes en une passe */
	    for (j = 0; j < K; j++) {
		Tcl_ListObjAppendElement(NULL, cols, fo[j]);
		Tcl_DecrRefCount(fo[j]);
	    }
	} else if (np == K) {
	    /* une composante à la fois, chacune compilée (et par blocs) */
	    MapRep *rp = CurRep();

	    if (rp != NULL) {
		rp->pass = "per-component";
	    }
	    for (j = 0; j < K; j++) {
		av[ac] = pv[j];
		if (rp != NULL) {
		    rp->comp = (int) j;
		}
		if (TypeMapPlain(interp, ac + 1, av) != TCL_OK) {
		    break;
		}
		Tcl_ListObjAppendElement(NULL, cols, Tcl_GetObjResult(interp));
		Tcl_ResetResult(interp);
	    }
	    if (j < K) {
		/* l'erreur telle que l'élément par élément la donne */
		Tcl_ResetResult(interp);
		Tcl_SetListObj(cols, 0, NULL);
	    }
	}
    }
    {
	Tcl_Size nc;

	Tcl_ListObjLength(NULL, cols, &nc);
	if (nc != K) {
	    /* le corps entier, élément par élément, puis les colonnes */
	    Tcl_Obj *r, **rv;
	    Tcl_Size nr, i;
	    MapRep *rp = CurRep();

	    if (rp != NULL) {
		rp->comp = -1;
		rp->pass = "tuple by expr";
		RepSetObj(&rp->body, NULL);
		rp->blocks = rp->elementwise = rp->expr = 0;
		RepWhy(rp, Tcl_NewStringObj("tuple: the components do not "
			"split or vectorize, by expr", -1));
	    }
	    av[ac] = content;
	    if (TypeMapPlain(interp, ac + 1, av) != TCL_OK) {
		goto done;
	    }
	    r = Tcl_GetObjResult(interp);
	    Tcl_IncrRefCount(r);
	    Tcl_ResetResult(interp);
	    if (Tcl_ListObjGetElements(interp, r, &nr, &rv) != TCL_OK) {
		Tcl_DecrRefCount(r);
		goto done;
	    }
	    for (j = 0; j < K; j++) {
		Tcl_ListObjAppendElement(NULL, cols, Tcl_NewListObj(0, NULL));
	    }
	    for (i = 0; i < nr; i++) {
		Tcl_Obj **tv, *cj;
		Tcl_Size nt;

		if (Tcl_ListObjGetElements(interp, rv[i], &nt, &tv) != TCL_OK
			|| nt != K) {
		    if (nt != K) {
			Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map: the "
				"body gives %" TCL_SIZE_MODIFIER "d values for "
				"element %" TCL_SIZE_MODIFIER "d, %s needs %"
				TCL_SIZE_MODIFIER "d", nt, i, outT->name, K));
		    }
		    Tcl_DecrRefCount(r);
		    goto done;
		}
		for (j = 0; j < K; j++) {
		    Tcl_ListObjIndex(NULL, cols, j, &cj);
		    if (Tcl_IsShared(cj)) {
			cj = Tcl_DuplicateObj(cj);
			Tcl_ListObjReplace(NULL, cols, j, 1, 1, &cj);
		    }
		    Tcl_ListObjAppendElement(NULL, cj, tv[j]);
		}
	    }
	    Tcl_DecrRefCount(r);
	}
    }
    /* chaque colonne dans le type de son champ */
    {
	Tcl_Obj **cv, *out = Tcl_NewListObj(0, NULL);

	Tcl_IncrRefCount(out);
	Tcl_ListObjGetElements(NULL, cols, &nf, &cv);
	for (j = 0; j < K; j++) {
	    char what[200];
	    Tcl_Obj *c;

	    snprintf(what, sizeof(what), "result \"%s\"",
		    outT->fields[j].name ? Tcl_GetString(outT->fields[j].name)
		    : "?");
	    c = MapColumnAs(interp, outT->fields[j].type, cv[j], what);
	    if (c == NULL) {
		Tcl_DecrRefCount(out);
		goto done;
	    }
	    Tcl_ListObjAppendElement(NULL, out, c);
	}
	if (inl) {
	    res = out;		/* une colonne par champ */
	} else {
	    /* un produit nommé : la liste de ses valeurs */
	    Tcl_Obj **ov, *rows = Tcl_NewListObj(0, NULL), *c;
	    Tcl_Size n = 0, i;
	    TclType *lt = TclTypeListOf(interp, outT);

	    Tcl_IncrRefCount(rows);
	    Tcl_ListObjGetElements(NULL, out, &nf, &ov);
	    Tcl_ListObjLength(NULL, ov[0], &n);
	    for (i = 0; i < n; i++) {
		Tcl_Obj *row = Tcl_NewListObj(0, NULL), *e;

		for (j = 0; j < K; j++) {
		    Tcl_ListObjIndex(NULL, ov[j], i, &e);
		    Tcl_ListObjAppendElement(NULL, row, e);
		}
		Tcl_ListObjAppendElement(NULL, rows, row);
	    }
	    Tcl_DecrRefCount(out);
	    c = (lt != NULL) ? TclTypedConform(interp, lt, rows) : NULL;
	    Tcl_DecrRefCount(rows);
	    if (c == NULL) {
		goto done;
	    }
	    Tcl_IncrRefCount(c);
	    res = TclNewAnnotated(interp, lt, -1, c);
	    Tcl_DecrRefCount(c);
	    if (res == NULL) {
		goto done;
	    }
	    Tcl_IncrRefCount(res);
	    out = res;
	}
	Tcl_SetObjResult(interp, out);
	Tcl_DecrRefCount(out);
	res = NULL;
	rc = TCL_OK;
    }
  done:
    if (parts != NULL) {
	Tcl_DecrRefCount(parts);
    }
    if (cols != NULL) {
	Tcl_DecrRefCount(cols);
    }
    Tcl_DecrRefCount(names);
    Tcl_DecrRefCount(keep);
    Tcl_Free(av);
    return rc;
}

/*
 * type map -in VAR(CHEMIN) varList ?varList liste ...? corps (v17w)
 *
 * Calcule comme type map, la première varList liée à ce que désigne le
 * chemin dans la variable, et écrit le résultat au même endroit : une
 * valeur par colonne du chemin (un tuple pour une fenêtre). Le type de la
 * sortie est celui de la cible ; une annotation du corps est vérifiée une
 * fois (elle doit y entrer). Tout ou rien : les colonnes sont calculées,
 * puis écrites d'un coup par le chemin. Rend la nouvelle valeur.
 */
static int TypeMapCmd(Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);

static TclType *
MapInElemType(Tcl_Obj *col)
{
    TclType *tp = NULL;

    if (TclAnnotInfo(col, NULL, &tp, NULL, NULL) != 1 || tp == NULL) {
	return NULL;
    }
    while (tp->kind != TCLT_LIST && tp->under != NULL) {
	tp = tp->under;
    }
    return (tp->kind == TCLT_LIST) ? tp->elem : NULL;
}

/* Des éléments qui ne vérifient rien de plus qu'un nombre : int ou double
 * (ou un nominal sur eux, sans règle de validation), sans prédicat. */
static int
MapInPlainCells(Tcl_Interp *interp, TclType *const *tt, Tcl_Size K)
{
    Tcl_Size j;

    for (j = 0; j < K; j++) {
	TclType *t = tt[j];

	if (t == NULL || (t->kind != TCLT_INT && t->kind != TCLT_DOUBLE)
		|| t->pred != NULL || t->binLink != NULL || t->bitWidth > 0
		|| (t->nominal && t->under != NULL
		    && TclTypeFindRule(TclTypeGetData(interp), t->under->name, t->name))) {
	    return 0;
	}
    }
    return 1;
}

static int
TypeMapIn(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Tcl_Obj *target, *nameObj = NULL, *pathObj = NULL, *cur = NULL;
    Tcl_Obj *body, *content = NULL, *cols = NULL, **av = NULL, **cv;
    Tcl_Obj *parts = NULL, **wv = NULL;
    TclType *outT = NULL, *tt[64];
    Tcl_Size K, j, ac, tlen, nc;
    const char *t, *par;
    int annotated, inl = 0, err = 0, rc = TCL_ERROR;

    if (objc < 6 || (objc % 2) != 0) {
	Tcl_WrongNumArgs(interp, 2, objv, "-in varName(path) varList "
		"?varList list ...? body");
	return TCL_ERROR;
    }
    target = objv[3];
    body = objv[objc - 1];
    t = Tcl_GetStringFromObj(target, &tlen);
    par = (const char *) memchr(t, '(', (size_t) tlen);
    if (par != NULL && tlen > 0 && t[tlen - 1] == ')' && par > t) {
	nameObj = Tcl_NewStringObj(t, par - t);
	pathObj = Tcl_NewStringObj(par + 1, tlen - (par - t) - 2);
    } else {
	nameObj = Tcl_NewStringObj(t, tlen);
    }
    Tcl_IncrRefCount(nameObj);
    if (pathObj != NULL) {
	Tcl_IncrRefCount(pathObj);
    }
    cur = Tcl_ObjGetVar2(interp, nameObj, pathObj, TCL_LEAVE_ERR_MSG);
    if (cur == NULL) {
	goto done;
    }
    Tcl_IncrRefCount(cur);

    /* le nombre de colonnes : les variables de la première varList */
    if (MapSpecTyped(objv[4])) {
	const char *st = Tcl_GetString(objv[4]);
	TclType *pt = TclTypeParse(interp, st, (Tcl_Size) strlen(st));

	if (pt == NULL) {
	    goto done;
	}
	K = (pt->kind == TCLT_PRODUCT) ? pt->nfields : 1;
    } else if (Tcl_ListObjLength(interp, objv[4], &K) != TCL_OK) {
	goto done;
    }
    if (K < 1 || K > 64) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj("type map -in: the first "
		"varList names the columns of the target (1 to 64)", -1));
	goto done;
    }
    /* le type des éléments de chaque colonne de la cible (NULL : libre) */
    if (K == 1) {
	tt[0] = MapInElemType(cur);
    } else {
	if (Tcl_ListObjGetElements(interp, MListContent(cur), &nc, &cv)
		!= TCL_OK) {
	    goto done;
	}
	if (nc != K) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map -in: %s has %"
		    TCL_SIZE_MODIFIER "d columns, and the first varList "
		    "names %" TCL_SIZE_MODIFIER "d", t, nc, K));
	    goto done;
	}
	for (j = 0; j < K; j++) {
	    tt[j] = MapInElemType(cv[j]);
	}
    }

    /* une annotation du corps : vérifiée une fois contre la cible */
    annotated = MapBodyType(interp, body, &outT, &content, &inl, &err);
    if (err) {
	goto done;
    }
    if (annotated) {
	Tcl_Size Kd = (outT->kind == TCLT_PRODUCT) ? outT->nfields : 1;

	if (Kd != K) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map -in: the body "
		    "gives %s, %s needs %" TCL_SIZE_MODIFIER "d value%s",
		    outT->name, t, K, K > 1 ? "s" : ""));
	    goto done;
	}
	for (j = 0; j < K; j++) {
	    TclType *dj = (outT->kind == TCLT_PRODUCT)
		    ? outT->fields[j].type : outT;

	    if (tt[j] != NULL && dj != NULL && !TclTypeEnters(tt[j], dj)) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map -in: the "
			"body gives %s, which does not enter %s (column %"
			TCL_SIZE_MODIFIER "d of %s)", dj->name, tt[j]->name,
			j, t));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "MISMATCH",
			(char *) NULL);
		goto done;
	    }
	}
    }

    /* les colonnes, calculées comme type map */
    av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) objc);
    av[0] = objv[0];
    av[1] = objv[1];
    av[2] = objv[4];
    av[3] = cur;
    ac = 4;
    for (j = 5; j < objc - 1; j++) {
	av[ac++] = objv[j];
    }
    cols = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(cols);
    {
	MapRep *rp = CurRep();

	if (rp != NULL) {
	    const char *w = (pathObj == NULL) ? "the whole variable (no path)"
		    : (TclTypeOpsMode() != TCL_TYPE_OPS_ON)
		    ? "typed operations are not on"
		    : !MapInPlainCells(interp, tt, K)
		    ? "the target elements are not plain numbers" : NULL;

	    for (j = 0; w == NULL && j < K; j++) {
		if (tt[j]->refine || tt[j]->kind != TCLT_DOUBLE) {
		    w = "the target elements are not double";
		}
	    }
	    if (w != NULL) {
		RepWhy(rp, Tcl_ObjPrintf("direct write: %s", w));
	    }
	}
    }
    if (pathObj != NULL && TclTypeOpsMode() == TCL_TYPE_OPS_ON
	    && MapInPlainCells(interp, tt, K)) {
	/* v17x : des doubles en cases ; calculés et écrits bloc par bloc,
	 * à leur pas, dans des cases neuves installées à la fin */
	int direct = 1;
	Tcl_Obj *txt = annotated ? content : body, *pl = NULL, **pv;
	Tcl_Size np;

	for (j = 0; j < K; j++) {
	    direct &= !tt[j]->refine && tt[j]->kind == TCLT_DOUBLE;
	}
	if (direct && annotated) {
	    /* une annotation de doubles seulement (sinon sa conversion) */
	    for (j = 0; j < K; j++) {
		TclType *dj = (outT->kind == TCLT_PRODUCT)
			? outT->fields[j].type : outT;

		direct &= (dj != NULL && dj->kind == TCLT_DOUBLE
			&& !dj->refine && MapInPlainCells(interp, &dj, 1));
	    }
	    if (!direct) {
		RepWhy(CurRep(), Tcl_NewStringObj("direct write: the body "
			"annotation is not all double", -1));
	    }
	}
	if (direct && txt != NULL) {
	    if (K == 1) {
		pl = Tcl_NewListObj(1, &txt);
	    } else {
		Tcl_Size bl;
		const char *bt = Tcl_GetStringFromObj(txt, &bl);

		pl = MapTupleSplit(bt, bl);
	    }
	}
	if (pl != NULL) {
	    Tcl_IncrRefCount(pl);
	    Tcl_ListObjGetElements(NULL, pl, &np, &pv);
	    if (np == K && MapTupleFast(interp, ac, av, pv, K, NULL, nameObj,
		    Tcl_GetString(pathObj))) {
		Tcl_Obj *nv = Tcl_ObjGetVar2(interp, nameObj, NULL,
			TCL_LEAVE_ERR_MSG);

		Tcl_DecrRefCount(pl);
		if (nv != NULL) {
		    Tcl_SetObjResult(interp, nv);
		    rc = TCL_OK;
		}
		goto done;
	    }
	    Tcl_DecrRefCount(pl);
	}
    }
    if (K == 1 || annotated) {
	av[ac] = body;
	if (TypeMapCmd(interp, ac + 1, av) != TCL_OK) {
	    goto done;
	}
	if (K == 1) {
	    Tcl_ListObjAppendElement(NULL, cols, Tcl_GetObjResult(interp));
	} else {
	    Tcl_SetListObj(cols, 0, NULL);
	    if (Tcl_ListObjGetElements(interp, Tcl_GetObjResult(interp), &nc,
		    &wv) != TCL_OK) {
		goto done;
	    }
	    Tcl_ListObjReplace(NULL, cols, 0, 0, nc, wv);
	}
	Tcl_ResetResult(interp);
    } else {
	/* un tuple sans annotation : une composante à la fois */
	Tcl_Obj **pv, *fo[64];
	Tcl_Size np, bl;
	const char *bt = Tcl_GetStringFromObj(body, &bl);

	parts = MapTupleSplit(bt, bl);
	if (parts == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map -in: %s has %"
		    TCL_SIZE_MODIFIER "d columns: the body must give as many "
		    "values, ($a, $b ...)", t, K));
	    goto done;
	}
	Tcl_IncrRefCount(parts);
	Tcl_ListObjGetElements(NULL, parts, &np, &pv);
	if (np != K) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map -in: the body "
		    "gives %" TCL_SIZE_MODIFIER "d value%s, %s needs %"
		    TCL_SIZE_MODIFIER "d", np, np > 1 ? "s" : "", t, K));
	    goto done;
	}
	if (MapTupleFast(interp, ac, av, pv, K, fo, NULL, NULL)) {
	    /* v17x : les K composantes en une passe */
	    for (j = 0; j < K; j++) {
		Tcl_ListObjAppendElement(NULL, cols, fo[j]);
		Tcl_DecrRefCount(fo[j]);
	    }
	} else for (j = 0; j < K; j++) {
	    MapRep *rp = CurRep();

	    if (rp != NULL) {
		rp->pass = "per-component";
		rp->comp = (int) j;
	    }
	    av[ac] = pv[j];
	    if (TypeMapCmd(interp, ac + 1, av) != TCL_OK) {
		goto done;
	    }
	    Tcl_ListObjAppendElement(NULL, cols, Tcl_GetObjResult(interp));
	    Tcl_ResetResult(interp);
	}
    }

    /* l'écriture, d'un coup, par le chemin (ou la variable entière) */
    {
	Tcl_Obj **sv = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
		* (size_t) (K + 2)), *setCmd = Tcl_NewStringObj("::set", -1);

	Tcl_Obj *held = Tcl_NewListObj(0, NULL);

	Tcl_IncrRefCount(setCmd);
	Tcl_IncrRefCount(held);
	Tcl_ListObjGetElements(NULL, cols, &nc, &cv);
	sv[0] = setCmd;
	sv[1] = target;
	for (j = 0; j < nc; j++) {
	    /* le contenu nu : c'est la cible qui le range dans son type
	     * (validation, cases, prédicats), comme une affectation ; des
	     * nombres sans autre règle : la colonne déjà dans le type des
	     * éléments (le chemin d'écriture n'a rien à revérifier) */
	    if (pathObj != NULL && j < K && MapInPlainCells(interp, &tt[j], 1)
		    && !tt[j]->refine) {
		Tcl_Obj *cj = MapColumnAs(interp, tt[j], cv[j], "result");

		if (cj == NULL) {
		    Tcl_DecrRefCount(setCmd);
		    Tcl_DecrRefCount(held);
		    Tcl_Free(sv);
		    goto done;
		}
		Tcl_ListObjAppendElement(NULL, held, cj);
		sv[2 + j] = cj;
	    } else {
		sv[2 + j] = TCL_ANNOT_CONTENT(cv[j]);
	    }
	}
	cv = sv + 2;
	if (pathObj != NULL && MapInPlainCells(interp, tt, K)
		&& TclTypeOpsMode() == TCL_TYPE_OPS_ON
		&& TclTypePathWriteCellColumns(interp, nameObj,
			Tcl_GetString(pathObj), nc, cv)) {
	    MapRep *rp = CurRep();

	    rc = TCL_OK;		/* écrit dans les cases */
	    if (rp != NULL) {
		Tcl_Obj *now = Tcl_ObjGetVar2(interp, nameObj, NULL, 0);

		RepSetObj(&rp->write, Tcl_NewStringObj((now != NULL
			&& TclIsCompact(MListContent(now)))
			? "columns into cells" : "columns into objects", -1));
	    }
	} else if (pathObj == NULL && nc == 1) {
	    rc = (Tcl_ObjSetVar2(interp, nameObj, NULL, cv[0],
		    TCL_LEAVE_ERR_MSG) != NULL) ? TCL_OK : TCL_ERROR;
	    if (CurRep() != NULL) {
		RepSetObj(&CurRep()->write, Tcl_NewStringObj("set (the "
			"whole variable)", -1));
	    }
	} else {
	    rc = Tcl_EvalObjv(interp, (int) (nc + 2), sv, 0);
	    if (CurRep() != NULL) {
		RepSetObj(&CurRep()->write, Tcl_NewStringObj("set (by the "
			"path, each value checked)", -1));
	    }
	}
	Tcl_DecrRefCount(setCmd);
	Tcl_Free(sv);
	Tcl_DecrRefCount(held);
	if (rc == TCL_OK) {
	    Tcl_Obj *nv = Tcl_ObjGetVar2(interp, nameObj, NULL,
		    TCL_LEAVE_ERR_MSG);

	    if (nv == NULL) {
		rc = TCL_ERROR;
	    } else {
		Tcl_SetObjResult(interp, nv);
	    }
	}
    }

  done:
    if (parts != NULL) {
	Tcl_DecrRefCount(parts);
    }
    if (cols != NULL) {
	Tcl_DecrRefCount(cols);
    }
    if (av != NULL) {
	Tcl_Free(av);
    }
    if (cur != NULL) {
	Tcl_DecrRefCount(cur);
    }
    Tcl_DecrRefCount(nameObj);
    if (pathObj != NULL) {
	Tcl_DecrRefCount(pathObj);
    }
    return rc;
}

static int
TypeMapCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    const char *opt = (objc > 2) ? Tcl_GetString(objv[2]) : "";
    int optc = (strcmp(opt, "-sum") == 0 || strcmp(opt, "-min") == 0
	    || strcmp(opt, "-max") == 0) ? 1 : (strcmp(opt, "-fold") == 0
	    && objc > 3) ? 2 : 0;
    Tcl_Size k;

    if (strcmp(opt, "-in") == 0) {
	return TypeMapIn(interp, objc, objv);	/* v17w */
    }
    if (objc >= 4 + optc) {
	int typed = (TclAnnotInfo(objv[objc - 1], NULL, NULL, NULL, NULL)
		!= 0);

	for (k = 2 + optc; !typed && k < objc - 1; k += 2) {
	    typed = MapSpecTyped(objv[k]);
	}
	if (typed) {
	    return TypeMapTyped(interp, objc, objv, optc);
	}
    }
    return TypeMapPlain(interp, objc, objv);
}

static int
TypeMapPlain(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    const char *opt = (objc > 2) ? Tcl_GetString(objv[2]) : "";

    if (strcmp(opt, "-sum") == 0 || strcmp(opt, "-min") == 0
	    || strcmp(opt, "-max") == 0) {
	Tcl_Obj **av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
		* (size_t) objc), *r;
	int rc;
	MapFold cells;

	if (objc == 6) {
	    /* -min {v} L {($v)} sur des cases : la liste elle-même, sans la
	     * recopier (le cas des colonnes d'une boîte englobante) */
	    Tcl_Obj **vv, *c;
	    Tcl_Size nv, bl;
	    const char *b = Tcl_GetStringFromObj(objv[5], &bl), *vn;
	    const unsigned char *data;
	    size_t stride;
	    Tcl_Size cn;
	    int ckind, csize;

	    while (bl > 0 && isspace(UCHAR(*b))) {
		b++;
		bl--;
	    }
	    while (bl > 0 && isspace(UCHAR(b[bl - 1]))) {
		bl--;
	    }
	    if (Tcl_ListObjGetElements(NULL, objv[3], &nv, &vv) == TCL_OK
		    && nv == 1 && bl >= 3 && b[0] == '(' && b[1] == '$'
		    && b[bl - 1] == ')'
		    && (Tcl_Size) strlen(vn = Tcl_GetString(vv[0])) == bl - 3
		    && memcmp(vn, b + 2, bl - 3) == 0
		    && (c = MListContent(objv[4])) != NULL
		    && TclCompactScalarInfo(c, &cn, &data, &stride, &ckind,
			    &csize) && cn > 0) {
		Tcl_Free(av);
		if (CurRep() != NULL) {
		    MapRep *rp = CurRep();

		    rp->pass = "reduce (cells read in place)";
		    rp->elements = cn;
		    rp->blocks += cn;
		    RepBody(rp, Tcl_NewStringObj("identity", -1));
		}
		return (opt[1] == 's') ? TypeMapSum(interp, objv[4])
			: TypeMapMinMax(interp, objv[4], opt[2] == 'a');
	    }
	}
	av[0] = objv[0];
	av[1] = objv[1];
	memcpy(av + 2, objv + 3, sizeof(Tcl_Obj *) * (size_t) (objc - 3));
	cells.name = NULL;		/* (pas un cumul : des cases) */
	cells.init = NULL;
	rc = TclTypeMapList(interp, objc - 1, av, &cells);
	Tcl_Free(av);
	if (rc != TCL_OK) {
	    return rc;
	}
	r = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(r);
	Tcl_ResetResult(interp);
	rc = (opt[1] == 's') ? TypeMapSum(interp, r)
		: TypeMapMinMax(interp, r, opt[2] == 'a');
	Tcl_DecrRefCount(r);
	return rc;
    }
    if (strcmp(opt, "-fold") == 0) {
	/* -fold {s init} : un cumul ; le résultat est la dernière valeur */
	Tcl_Obj **fv, **av;
	Tcl_Size nf;
	MapFold f;
	int rc;

	if (objc < 4 || Tcl_ListObjGetElements(interp, objv[3], &nf, &fv)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
	if (nf != 2) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj("type map: -fold needs "
		    "{name initialValue}", -1));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "MAP", (char *) NULL);
	    return TCL_ERROR;
	}
	f.name = fv[0];
	f.init = fv[1];
	Tcl_IncrRefCount(f.name);
	Tcl_IncrRefCount(f.init);
	av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) objc);
	av[0] = objv[0];
	av[1] = objv[1];
	memcpy(av + 2, objv + 4, sizeof(Tcl_Obj *) * (size_t) (objc - 4));
	rc = TclTypeMapList(interp, objc - 2, av, &f);
	Tcl_Free(av);
	Tcl_DecrRefCount(f.name);
	Tcl_DecrRefCount(f.init);
	return rc;
    }
    if (objc >= 5 && (objc % 2) == 1) {
	/* v17x : une colonne de flottants en une passe (le résultat de la
	 * boucle par blocs quand aucun élément n'y est marqué) */
	Tcl_Obj *one;

	if (MapTupleFast(interp, objc - 1, objv, &objv[objc - 1], 1, &one,
		NULL, NULL)) {
	    Tcl_SetObjResult(interp, one);
	    Tcl_DecrRefCount(one);
	    return TCL_OK;
	}
    }
    return TclTypeMapList(interp, objc, objv, NULL);
}

int
TclTypeMapList(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[],
	const MapFold *fold)
{
    Tcl_Obj **ev;
    Tcl_Size k, j, nv, nc, m = 2, cap;
    Tcl_Obj **vars, **cols;
    int rc, multi = 0;

    if (objc < 5 || (objc - 3) % 2 != 0) {
	return TypeMapCore(interp, objc, objv, fold);	/* (le message) */
    }
    for (k = 2; k < objc - 1; k += 2) {
	if (Tcl_ListObjLength(NULL, objv[k], &nv) == TCL_OK && nv > 1) {
	    multi = 1;
	}
    }
    if (!multi) {
	return TypeMapCore(interp, objc, objv, fold);
    }
    cap = 2 * objc + 64;
    ev = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) cap);
    ev[0] = objv[0];
    ev[1] = objv[1];
    rc = TCL_OK;
    for (k = 2; k < objc - 1 && rc == TCL_OK; k += 2) {
	Tcl_Obj *vl = Tcl_DuplicateObj(objv[k]), *cl;

	Tcl_IncrRefCount(vl);
	cl = Tcl_DuplicateObj(MListContent(objv[k + 1]));
	Tcl_IncrRefCount(cl);
	if (Tcl_ListObjGetElements(interp, vl, &nv, &vars) != TCL_OK) {
	    rc = TCL_ERROR;
	} else if (nv <= 1) {
	    ev[m++] = objv[k];
	    ev[m++] = objv[k + 1];
	    Tcl_IncrRefCount(objv[k]);
	    Tcl_IncrRefCount(objv[k + 1]);
	} else if (Tcl_ListObjGetElements(interp, cl, &nc, &cols) != TCL_OK) {
	    rc = TCL_ERROR;
	} else if (nc != nv) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map: {%s} needs a "
		    "list of %" TCL_SIZE_MODIFIER "d columns, not %"
		    TCL_SIZE_MODIFIER "d", Tcl_GetString(objv[k]), nv, nc));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "MAP", (char *) NULL);
	    rc = TCL_ERROR;
	} else {
	    if (m + 2 * nv + objc + 1 > cap) {
		cap = m + 2 * nv + objc + 64;
		ev = (Tcl_Obj **) Tcl_Realloc(ev, sizeof(Tcl_Obj *)
			* (size_t) cap);
	    }
	    for (j = 0; j < nv; j++) {
		ev[m] = Tcl_NewListObj(1, &vars[j]);
		Tcl_IncrRefCount(ev[m++]);
		ev[m] = cols[j];
		Tcl_IncrRefCount(ev[m++]);
	    }
	}
	Tcl_DecrRefCount(vl);
	Tcl_DecrRefCount(cl);
	if (rc != TCL_OK) {
	    break;
	}
    }
    if (rc == TCL_OK) {
	ev[m] = objv[objc - 1];
	rc = TypeMapCore(interp, m + 1, ev, fold);
    }
    for (j = 2; j < m; j++) {
	Tcl_DecrRefCount(ev[j]);
    }
    Tcl_Free(ev);
    return rc;
}

/* un objet pour chaque valeur de l'élément I lue en cases (pour expr, ou
 * pour les variables après la commande) */
#define MAP_MATERIALIZE(I) \
    do {								\
	Tcl_Size k_, v_;						\
	for (k_ = 0, v_ = 0; k_ < npairs; k_++) {			\
	    if (pairs[k_].cdata != NULL && nkeep < npairs) {		\
		lastVals[v_] = TclCompactElement(pairs[k_].list, (I));	\
		if (lastVals[v_] != NULL) {				\
		    Tcl_IncrRefCount(lastVals[v_]);			\
		    keep[nkeep++] = lastVals[v_];			\
		}							\
	    }								\
	    v_ += pairs[k_].nvars;					\
	}								\
    } while (0)

struct MapPair {
    Tcl_Size nvars;
    Tcl_Obj **vars;
    Tcl_Size len;
    Tcl_Obj **elems;
    Tcl_Obj *list;
    Tcl_Obj *varList;
    const unsigned char *cdata;	/* en cases : lues directement */
    size_t cstride;
    int ckind, csize;
    Tcl_Size estride;		/* pas dans elems (vue d'objets) */
    Tcl_Obj *coll;		/* v18n : la liste telle que donnée (une
				 * collection typée : ses éléments sortent
				 * typés, comme dans foreach) */
};

/* v18n : l'élément E de la paire tel que la boucle le donne à sa
 * variable : typé s'il sort d'une collection typée (rend E ou un objet
 * neuf, compte 0) */
static Tcl_Obj *
MapLoopElem(const struct MapPair *pr, Tcl_Obj *e)
{
    if (e == NULL || pr->nvars != 1 || pr->coll == NULL
	    || !TclIsAnnotated(pr->coll)) {
	return e;
    }
    return TclAnnotElemLike(pr->coll, e, 1);
}

/*
 * Le rassemblement d'un bloc : pour chaque variable de boucle lue par
 * l'expression, ses nb valeurs à partir de l'élément i0 dans la colonne de
 * son rang (la dernière variable du même nom l'emporte, comme dans la
 * boucle). Un élément est marqué quand l'une de ses valeurs n'est pas un
 * flottant simple, ou quand un élément d'une liste à plusieurs variables
 * n'est pas une liste : il repasse par le chemin élément par élément, qui
 * décide (TclTypeMEval, expr, ou l'erreur). Les cases de flottants sont copiées
 * telles quelles (MDRun les prend telles quelles aussi, nan compris).
 */
static void
TypeMapGather(const struct MapPair *pairs, Tcl_Size npairs,
	const int *slotOf, double *const *cols, Tcl_WideInt *const *icols,
	Tcl_Size i0, int nb, unsigned char *bad, unsigned char *ibad,
	int asIs)
{
    Tcl_Size k, v = 0;
    int e;
    MNum t;

    /* bad : l'élément n'est pas tout en doubles ; ibad : pas tout en
     * entiers (sans programme entier, icols NULL : toujours marqué) */
    memset(bad, 0, nb);
    memset(ibad, icols == NULL, nb);
    for (k = 0; k < npairs; k++) {
	const struct MapPair *pr = &pairs[k];

	if (pr->cdata != NULL) {
	    int s = slotOf[v++];

	    if (s < 0) {
		continue;
	    }
	    {
		const unsigned char *c = pr->cdata + (size_t) i0 * pr->cstride;
		double *col = cols[s];

		if (pr->ckind == 2) {
		    memset(ibad, 1, nb);
		    if (pr->csize == 8) {
			if (pr->cstride == 8) {
			    memcpy(col, c, (size_t) nb * 8);
			} else if (pr->cstride % 8 == 0
				&& ((uintptr_t) c % 8) == 0) {
			    /* à pas (une fenêtre) : lecture typée */
			    const double *cd = (const double *) c;
			    size_t s8 = pr->cstride / 8;

			    for (e = 0; e < nb; e++) {
				col[e] = cd[(size_t) e * s8];
			    }
			} else {
			    for (e = 0; e < nb; e++) {
				memcpy(&col[e], c + (size_t) e * pr->cstride, 8);
			    }
			}
		    } else {
			for (e = 0; e < nb; e++) {
			    float f;

			    memcpy(&f, c + (size_t) e * pr->cstride, 4);
			    col[e] = f;
			}
		    }
		} else {
		    /* des entiers en cases */
		    Tcl_WideInt *ic = icols ? icols[s] : NULL;

		    memset(bad, 1, nb);
		    if (ic == NULL) {
			continue;
		    }
		    for (e = 0; e < nb; e++) {
			const unsigned char *cp = c + (size_t) e * pr->cstride;

			switch (pr->csize) {
			case 1:
			    ic[e] = pr->ckind ? (Tcl_WideInt) *(uint8_t *) cp
				    : (Tcl_WideInt) *(int8_t *) cp;
			    break;
			case 2: {
			    uint16_t u; int16_t s16;

			    memcpy(&u, cp, 2); memcpy(&s16, cp, 2);
			    ic[e] = pr->ckind ? (Tcl_WideInt) u : s16;
			    break;
			}
			case 4: {
			    uint32_t u; int32_t s32;

			    memcpy(&u, cp, 4); memcpy(&s32, cp, 4);
			    ic[e] = pr->ckind ? (Tcl_WideInt) u : s32;
			    break;
			}
			default: {
			    uint64_t u;

			    memcpy(&u, cp, 8);
			    if (pr->ckind && u > (uint64_t) WIDE_MAX) {
				ibad[e] = 1;	/* trop grand */
			    }
			    ic[e] = (Tcl_WideInt) u;
			}
			}
		    }
		}
	    }
	    continue;
	}
	if (pr->nvars == 1) {
	    int s = slotOf[v++];

	    if (s >= 0) {
		Tcl_Obj *const *el = pr->elems + i0 * pr->estride;
		Tcl_Size es = pr->estride;
		double *col = cols[s];
		Tcl_WideInt *ic = icols ? icols[s] : NULL;

		for (e = 0; e < nb; e++) {
		    Tcl_Obj *o;

#if defined(__GNUC__)
		    if (e + 8 < nb) {	/* l'objet de dans 8 : déjà demandé */
			__builtin_prefetch(el[(e + 8) * es]);
		    }
#endif
		    o = TCL_ANNOT_CONTENT(el[e * es]);
		    if (TclHasInternalRep(o, &tclDoubleType)
			    && !isnan(o->internalRep.doubleValue)) {
			col[e] = o->internalRep.doubleValue;
			ibad[e] = 1;
		    } else if (TclTypeMNumOf(o, &t)) {
			if (t.isD == 1) {
			    col[e] = t.d;
			    ibad[e] = 1;
			} else {
			    bad[e] = 1;
			    if (ic != NULL) {
				ic[e] = t.w;
			    }
			}
		    } else {
			bad[e] = ibad[e] = 1;
		    }
		    if (asIs && !(bad[e] && ibad[e]) && !TclTypeMCanonText(o)) {
			bad[e] = ibad[e] = 1;	/* (v18n : rendu tel quel,
						 * son écriture compte) */
		    }
		}
	    }
	    continue;
	}
	for (e = 0; e < nb; e++) {
	    Tcl_Obj **parts;
	    Tcl_Size np, j;

	    if (Tcl_ListObjGetElements(NULL, MListContent(
		    pr->elems[(i0 + e) * pr->estride]), &np, &parts) != TCL_OK) {
		bad[e] = ibad[e] = 1;
		continue;
	    }
	    for (j = 0; j < pr->nvars; j++) {
		int s = slotOf[v + j];

		if (s < 0) {
		    continue;
		}
		if (j < np && TclTypeMNumOf(parts[j], &t)
			&& !(asIs && !TclTypeMCanonText(parts[j]))) {
		    if (t.isD == 1) {
			cols[s][e] = t.d;
			ibad[e] = 1;
		    } else {
			bad[e] = 1;
			if (icols != NULL) {
			    icols[s][e] = t.w;
			}
		    }
		} else {
		    bad[e] = ibad[e] = 1;
		}
	    }
	}
	v += pr->nvars;
    }
}

/* les variables qu'un sous-arbre lit */
static void
MMarkSlots(const MProg *g, int i, unsigned char *mark)
{
    const MNode *nd = &g->n[i];
    int k;

    switch (nd->kind) {
    case MN_CONST:
	return;
    case MN_VAR:
	mark[nd->slot] = 1;
	return;
    case MN_NEG: case MN_POS: case MN_NOT:
	MMarkSlots(g, nd->a, mark);
	return;
    case MN_COND:
	MMarkSlots(g, nd->a, mark);
	MMarkSlots(g, nd->b, mark);
	MMarkSlots(g, nd->c, mark);
	return;
    case MN_FUNC:
	for (k = 0; k < nd->nargs; k++) {
	    MMarkSlots(g, nd->args[k], mark);
	}
	return;
    default:
	MMarkSlots(g, nd->a, mark);
	MMarkSlots(g, nd->b, mark);
	return;
    }
}

/* l'opération du sommet d'un cumul découpé, comme MDRun la ferait ; 0 si
 * MDRun refuserait (résultat non fini) */
static int
MDCombine(int op, int fn, double x, double y, double *out)
{
    double r;

    switch (op) {
    case MD_ADD: r = x + y; break;
    case MD_SUB: r = x - y; break;
    case MD_MUL: r = x * y; break;
    case MD_DIV: if (y == 0.0) return 0; r = x / y; break;
    case MD_POW: r = pow(x, y); break;
    default:
	switch (fn) {
	case MF_POWF: r = pow(x, y); break;
	case MF_ATAN2: r = atan2(x, y); break;
	case MF_FMOD: if (y == 0.0) return 0; r = fmod(x, y); break;
	default: r = hypot(x, y); break;
	}
	break;
    }
    if (isnan(r) || isinf(r)) {
	return 0;
    }
    *out = r;
    return 1;
}

/*
 * v18m : le cache des programmes de type map. Le texte du corps est lu et
 * compilé une fois (MExpr, TclTypeMDCompile, MICompile) ; les appels suivants
 * reprennent le programme. Une entrée par texte, par interprète ; tenue
 * pendant l'appel (refs), détachée si la table est vidée en cours.
 */

#define MPC_MAX 512		/* au-delà : la table est vidée */
#define MPC_SUBS 6		/* sous-programmes d'un cumul gardés */

typedef struct MPSub {
    int node, isInt;
    MDProg p;
} MPSub;

typedef struct MPEntry {
    int refs, detached;
    MProg g;
    int root;
    MDProg dp, mi;
    int nsub;
    MPSub sub[MPC_SUBS];
} MPEntry;

static void
MPEntryFree(MPEntry *e)
{
    int k;

    TclTypeMProgFree(&e->g);
    if (e->dp.ops) {
	Tcl_Free(e->dp.ops);
    }
    if (e->mi.ops) {
	Tcl_Free(e->mi.ops);
    }
    for (k = 0; k < e->nsub; k++) {
	if (e->sub[k].p.ops) {
	    Tcl_Free(e->sub[k].p.ops);
	}
    }
    Tcl_Free(e);
}

static void
MPCacheClear(Tcl_HashTable *t)
{
    Tcl_HashSearch hs;
    Tcl_HashEntry *h;

    for (h = Tcl_FirstHashEntry(t, &hs); h != NULL;
	    h = Tcl_NextHashEntry(&hs)) {
	MPEntry *e = (MPEntry *) Tcl_GetHashValue(h);

	if (e->refs > 0) {
	    e->detached = 1;	/* libérée à la fin de l'appel en cours */
	} else {
	    MPEntryFree(e);
	}
    }
    Tcl_DeleteHashTable(t);
    Tcl_InitHashTable(t, TCL_STRING_KEYS);
}

static void
MPCacheDelete(void *cd, TCL_UNUSED(Tcl_Interp *))
{
    Tcl_HashTable *t = (Tcl_HashTable *) cd;

    MPCacheClear(t);
    Tcl_DeleteHashTable(t);
    Tcl_Free(t);
}

/* l'entrée du texte (tenue : MPRelease à la fin) ; lue et compilée la
 * première fois */
static MPEntry *
MPGet(Tcl_Interp *interp, const char *text)
{
    Tcl_HashTable *t = (Tcl_HashTable *) Tcl_GetAssocData(interp,
	    "tclMapProg", NULL);
    Tcl_HashEntry *h;
    MPEntry *e;
    int isNew;

    if (t == NULL) {
	t = (Tcl_HashTable *) Tcl_Alloc(sizeof(Tcl_HashTable));
	Tcl_InitHashTable(t, TCL_STRING_KEYS);
	Tcl_SetAssocData(interp, "tclMapProg", MPCacheDelete, t);
    }
    h = Tcl_FindHashEntry(t, text);
    if (h != NULL) {
	e = (MPEntry *) Tcl_GetHashValue(h);
	e->refs++;
	return e;
    }
    if (t->numEntries >= MPC_MAX) {
	MPCacheClear(t);
    }
    e = (MPEntry *) Tcl_Alloc(sizeof(MPEntry));
    memset(e, 0, sizeof(MPEntry));
    e->root = TclTypeMParse(&e->g, text, 0);
    if (e->root >= 0 && e->g.rawConst != NULL && !TclTypeMFresh(&e->g, e->root)) {
	/* v18n : une constante qui peut être rendue telle quelle garde son
	 * écriture (0x1F, 1e3) : expr */
	MBadTree(&e->g, e->g.rawConst);
	e->root = -1;
    }
    if (!e->g.bad && TclTypeMDType(&e->g, e->root) == 1) {
	TclTypeMDCompile(&e->g, e->root, &e->dp);
	e->dp.ok = (e->dp.maxDepth <= 32);
    }
    if (!e->g.bad && MIType(&e->g, e->root)) {
	MICompile(&e->g, e->root, &e->mi);
	e->mi.ok = (e->mi.maxDepth <= 32);
    }
    h = Tcl_CreateHashEntry(t, text, &isNew);
    Tcl_SetHashValue(h, e);
    e->refs = 1;
    return e;
}

static void
MPRelease(MPEntry *e)
{
    if (--e->refs == 0 && e->detached) {
	MPEntryFree(e);
    }
}

/* le sous-programme du noeud (flottant ou entier) : du cache si possible,
 * sinon compilé dans *out (*owned : à libérer par l'appelant) */
static void
MPSubGet(MPEntry *e, const MProg *g, int node, int isInt, MDProg *out,
	int *owned)
{
    int k;

    *owned = 0;
    if (e != NULL) {
	for (k = 0; k < e->nsub; k++) {
	    if (e->sub[k].node == node && e->sub[k].isInt == isInt) {
		*out = e->sub[k].p;
		return;
	    }
	}
	if (e->nsub < MPC_SUBS) {
	    MPSub *s = &e->sub[e->nsub++];

	    memset(s, 0, sizeof(*s));
	    s->node = node;
	    s->isInt = isInt;
	    if (isInt) {
		MICompile(g, node, &s->p);
	    } else {
		TclTypeMDCompile(g, node, &s->p);
	    }
	    *out = s->p;
	    return;
	}
    }
    memset(out, 0, sizeof(*out));
    if (isInt) {
	MICompile(g, node, out);
    } else {
	TclTypeMDCompile(g, node, out);
    }
    *owned = 1;
}

static void *
MAAlloc(MArena *a, size_t sz)
{
    /* (au moins 16 : un tableau vide pris au bout de la réserve aurait
     * l'adresse de sa fin, et MAFree le croirait du tas) */
    sz = (sz == 0) ? 16 : (sz + 15) & ~(size_t) 15;
    if (a->used + sz <= sizeof(a->buf)) {
	void *p = a->buf.c + a->used;

	a->used += sz;
	return p;
    }
    return Tcl_Alloc(sz);
}

static void
MAFree(MArena *a, void *p)
{
    uintptr_t q = (uintptr_t) p, b = (uintptr_t) a->buf.c;

    if (p != NULL && (q < b || q >= b + sizeof(a->buf))) {
	Tcl_Free(p);
    }
}

static int
TypeMapCore(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[],
	const MapFold *fold)
{
    Tcl_Size npairs, k, j, n = -1, i, total = 0;
    Tcl_Obj *body, **res = NULL, *resList;
    MNum *num = NULL;		/* les résultats nombres (res[i] NULL) */
    const char *bt;
    Tcl_Size blen;
    MProg g;
    int root = -1, fast, allD = 1, allW = 1, rc = TCL_OK, asIs = 0;
    int cellsOut = 0;		/* -sum, -min, -max : entiers en cases */
    struct MapPair *pairs;
    int *slotOf = NULL;		/* rang de chaque variable de boucle dans
				 * le programme, ou -1 */
    MDProg dp;
    MNum *vals = NULL, *cnum = NULL;
    Tcl_Obj **lastVals = NULL, **keep = NULL;
    Tcl_Size nkeep = 0;
    int blk = 0;			/* par blocs */
    double **bcols = NULL, *bmem = NULL;
    unsigned char bbad[MD_BLK], ibad[MD_BLK], gbad[MD_BLK];
    Tcl_Size bStart = 0, bEnd = 0;
    int bAllGood = 0;
    /* le programme entier (mi, et iE pour un cumul) : quels programmes
     * servent par blocs */
    MDProg mi, iE;
    int dblOK = 0, intOK = 0, dblSplit = 0, intSplit = 0;
    Tcl_WideInt **icols = NULL, *imem = NULL;
    int iDepth = 0, dDepth = 0;
    /* -fold : s, sa valeur (nombre fNum, ou objet fObj), et le découpage
     * (fA : ce qui dépend de s, fE : le reste, calculé par blocs) */
    int fSlot = -1, fIsNum = 0, fStale = 0, split = 0, fOp = 0, fFn = 0;
    int eSumSlot = -1;		/* s + $v : la variable v (somme directe) */
    Tcl_Size iStart = 0;
    int fSLeft = 0, fAIsS = 0, fAMul = 0;	/* A = s, ou A = c * s */
    double fC = 0.0;
    MNum fNum;
    Tcl_Obj *fObj = NULL;
    MDProg dA, dE;
    MapRep *rep = CurRep();		/* v17y : le relevé demandé */
    Tcl_WideInt rBlk = 0, rElt = 0, rExpr = 0;
    Tcl_Obj *rWhy = NULL;
    Tcl_Size rN = 0;
    MPEntry *pe = NULL;		/* v18m : le programme du cache */
    int ownA = 1, ownE = 1, ownI = 1;
    MArena ma;			/* v18m : les petits tableaux, sur la pile */

    ma.used = 0;

    memset(&dA, 0, sizeof(dA));
    memset(&dE, 0, sizeof(dE));
    memset(&fNum, 0, sizeof(fNum));
    if (fold != NULL && fold->name == NULL) {
	/* pas un cumul : un résultat interne (-sum, -min, -max), les
	 * entiers en cases de 64 bits, sans objet par élément */
	cellsOut = 1;
	fold = NULL;
    }

    if (objc < 5 || (objc - 3) % 2 != 0) {
	Tcl_WrongNumArgs(interp, 2, objv, "?-sum|-min|-max|-fold {name init}? "
		"varList list ?varList list ...? {(expression)}");
	return TCL_ERROR;
    }
    body = objv[objc - 1];
    bt = Tcl_GetStringFromObj(body, &blen);
    {
	const char *s = bt, *e = bt + blen;

	while (s < e && isspace(UCHAR(*s))) {
	    s++;
	}
	while (e > s && isspace(UCHAR(e[-1]))) {
	    e--;
	}
	if (s == e || *s != '(' || e[-1] != ')') {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj("type map: the body "
		    "must be an expression in parentheses, {(...)}", -1));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "MAP", (char *) NULL);
	    return TCL_ERROR;
	}
    }
    npairs = (objc - 3) / 2;
    pairs = (struct MapPair *) MAAlloc(&ma, npairs * sizeof(struct MapPair));
    for (k = 0; k < npairs; k++) {
	Tcl_Obj *lo = MListContent(objv[3 + 2 * k]), *vbase;
	Tcl_Obj *const *vel;
	Tcl_Size vn, vst;
	int isView = 0;

	pairs[k].estride = 1;
	if (TclTypeOpsMode() != TCL_TYPE_OPS_OFF
		&& TclObjViewInfo(lo, &vbase, &vel, &vn, &vst)) {
	    /* 24/11 : une vue d'objets, lue dans sa base (tenue ici) */
	    lo = vbase;
	    isView = 1;
	} else if (TclHasInternalRep(lo, &tclListType)) {
	    lo = TclListObjCopy(NULL, lo);	/* comme lmap : à l'abri */
	}
	pairs[k].cdata = NULL;
	pairs[k].elems = NULL;
	pairs[k].list = lo;
	pairs[k].coll = objv[3 + 2 * k];
	Tcl_IncrRefCount(lo);
	/* la liste des noms à l'abri d'un changement de représentation (le
	 * littéral "x" lu comme nom de variable), comme lmap */
	pairs[k].varList = TclListObjCopy(NULL, objv[2 + 2 * k]);
	if (pairs[k].varList == NULL) {
	    pairs[k].varList = Tcl_NewObj();
	}
	Tcl_IncrRefCount(pairs[k].varList);
	if (isView) {
	    pairs[k].elems = (Tcl_Obj **) vel;
	    pairs[k].len = vn;
	    pairs[k].estride = vst;
	}
	if (Tcl_ListObjGetElements(interp, pairs[k].varList, &pairs[k].nvars,
		&pairs[k].vars) != TCL_OK
		|| (!isView && !(pairs[k].nvars == 1
		    && TclTypeOpsMode() != TCL_TYPE_OPS_OFF
		    && TclCompactScalarInfo(lo, &pairs[k].len, &pairs[k].cdata,
		    &pairs[k].cstride, &pairs[k].ckind, &pairs[k].csize))
		&& Tcl_ListObjGetElements(interp, lo, &pairs[k].len,
		&pairs[k].elems) != TCL_OK)) {
	    npairs = k + 1;
	    rc = TCL_ERROR;
	    goto done;
	}
	if (pairs[k].nvars == 0) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "type map: empty variable list", -1));
	    npairs = k + 1;
	    rc = TCL_ERROR;
	    goto done;
	}
	if (n >= 0 && pairs[k].len != n) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "type map: the lists have different lengths", -1));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "MAP", (char *) NULL);
	    npairs = k + 1;
	    rc = TCL_ERROR;
	    goto done;
	}
	n = pairs[k].len;
	total += pairs[k].nvars;
    }

    /* le programme : lu et compilé une fois par texte (v18m : gardé dans
     * le cache de l'interprète, partagé en lecture seule) */
    memset(&g, 0, sizeof(g));
    memset(&dp, 0, sizeof(dp));
    memset(&mi, 0, sizeof(mi));
    memset(&iE, 0, sizeof(iE));
    if (TclTypeOpsMode() != TCL_TYPE_OPS_OFF) {
	pe = MPGet(interp, bt);
	g = pe->g;			/* (badText : celui de l'entrée) */
	root = pe->root;
	/* v18n : un résultat qui peut être un opérande tel quel : chaque
	 * nombre lu doit être écrit comme un résultat (sinon expr, qui rend
	 * l'opérande avec son écriture) */
	asIs = (root >= 0 && !g.bad && !TclTypeMFresh(&g, root));
	dp = pe->dp;
	mi = pe->mi;
    } else {
	g.bad = 1;
	g.badText = NULL;		/* (les opérations typées éteintes) */
    }
    fast = !g.bad;

    /* les variables lues qui ne sont pas des variables de boucle : lues une
     * fois (l'expression est pure) */
    slotOf = (int *) MAAlloc(&ma, (total ? total : 1) * sizeof(int));
    vals = (MNum *) MAAlloc(&ma, ((g.nnames ? g.nnames : 1)) * sizeof(MNum));
    {
	Tcl_Size v = 0;

	for (k = 0; k < npairs; k++) {
	    for (j = 0; j < pairs[k].nvars; j++, v++) {
		Tcl_Size l;
		const char *nm = Tcl_GetStringFromObj(pairs[k].vars[j], &l);
		int s;

		slotOf[v] = -1;
		for (s = 0; fast && s < g.nnames; s++) {
		    Tcl_Size l2;
		    const char *t = Tcl_GetStringFromObj(g.names[s], &l2);

		    if (l == l2 && memcmp(nm, t, l) == 0) {
			slotOf[v] = s;	/* (la dernière l'emporte) */
		    }
		}
	    }
	}
	if (fold != NULL) {
	    const char *fn = Tcl_GetString(fold->name);

	    for (k = 0; k < npairs; k++) {
		for (j = 0; j < pairs[k].nvars; j++) {
		    if (strcmp(Tcl_GetString(pairs[k].vars[j]), fn) == 0) {
			Tcl_SetObjResult(interp, Tcl_ObjPrintf("type map: "
				"\"%s\" is both the -fold variable and a loop "
				"variable", fn));
			Tcl_SetErrorCode(interp, "TCL", "TYPE", "MAP",
				(char *) NULL);
			rc = TCL_ERROR;
			n = 0;		/* (rien à parcourir) */
		    }
		}
	    }
	    for (i = 0; fast && i < g.nnames; i++) {
		if (strcmp(Tcl_GetString(g.names[i]), fn) == 0) {
		    fSlot = (int) i;
		}
	    }
	    fObj = fold->init;
	    Tcl_IncrRefCount(fObj);
	    fIsNum = !TclIsAnnotated(fObj) && TclTypeMNumOf(fObj, &fNum)
		    && !(asIs && !TclTypeMCanonText(fObj));
	}
	for (i = 0; fast && i < g.nnames; i++) {
	    int loop = 0;

	    for (v = 0; v < total; v++) {
		loop |= (slotOf[v] == i);
	    }
	    if (!loop && i != fSlot) {
		Tcl_Obj *o = Tcl_ObjGetVar2(interp, g.names[i], NULL, 0);

		if (o == NULL || !TclTypeMNumOf(o, &vals[i])
			|| (asIs && !TclTypeMCanonText(o))) {
		    fast = 0;		/* absente ou pas un nombre : expr */
		    if (rep != NULL && rWhy == NULL) {
			rWhy = Tcl_ObjPrintf("expr: variable \"%s\" %s",
				Tcl_GetString(g.names[i]), (o == NULL)
				? "does not exist" : "is not a number");
			Tcl_IncrRefCount(rWhy);
		    }
		}
	    }
	}
    }

    res = NULL;			/* fait au premier résultat objet */
    num = (MNum *) MAAlloc(&ma, ((n > 0) ? n : 1) * sizeof(MNum));
    lastVals = (Tcl_Obj **) MAAlloc(&ma, (total ? total : 1) * sizeof(Tcl_Obj *));
    cnum = (MNum *) MAAlloc(&ma, (total ? total : 1) * sizeof(MNum));
    keep = (Tcl_Obj **) MAAlloc(&ma, (npairs ? npairs : 1) * sizeof(Tcl_Obj *));

    /* par blocs quand tout peut être en flottants : les colonnes du bloc
     * rassemblées dans de petits tableaux (lectures indépendantes), le
     * programme appliqué au bloc entier, et les éléments marqués repris
     * un par un par le chemin ci-dessous */
    if (fast && (dp.ok || mi.ok) && n > 1
	    && !TclTypeVecEnv(VEC_ENV_NOBLOCK)) {
	Tcl_Size v = 0;

	/* les valeurs lues une fois : des doubles pour le programme
	 * flottant, des entiers pour le programme entier ; chaque élément
	 * est ensuite classé au rassemblement */
	dblOK = dp.ok;
	intOK = mi.ok;
	for (i = 0; i < g.nnames; i++) {
	    int loop = 0;

	    for (v = 0; v < total; v++) {
		loop |= (slotOf[v] == i);
	    }
	    if (!loop && i != fSlot) {
		dblOK &= (vals[i].isD == 1);
		intOK &= (vals[i].isD == 0);
	    }
	}
	blk = dblOK || intOK;
    }
    if (blk && fold != NULL) {
	/* un cumul : par blocs seulement s'il se découpe. Le sommet est une
	 * opération binaire ; un côté (A) ne lit que s et des valeurs fixes,
	 * l'autre (E) ne lit pas s : E par blocs, puis s = A(s) op E, élément
	 * par élément, dans l'ordre (le résultat est celui de la boucle) */
	int r = root, L, R;
	const MNode *nd;

	blk = 0;
	while (r >= 0 && g.n[r].kind == MN_POS) {
	    r = g.n[r].a;
	}
	nd = (r >= 0) ? &g.n[r] : NULL;
	if (fSlot >= 0 && nd != NULL && (nd->kind == MN_ADD
		|| nd->kind == MN_SUB || nd->kind == MN_MUL
		|| nd->kind == MN_DIV || nd->kind == MN_POW
		|| (nd->kind == MN_FUNC && nd->nargs == 2
		&& (nd->fn == MF_POWF || nd->fn == MF_ATAN2
		|| nd->fn == MF_FMOD || nd->fn == MF_HYPOT)))) {
	    unsigned char *mL = (unsigned char *) MAAlloc(&ma, g.nnames + 1);
	    unsigned char *mR = (unsigned char *) MAAlloc(&ma, g.nnames + 1);
	    int aSide = -1, okA = 1;

	    L = (nd->kind == MN_FUNC) ? nd->args[0] : nd->a;
	    R = (nd->kind == MN_FUNC) ? nd->args[1] : nd->b;
	    memset(mL, 0, g.nnames + 1);
	    memset(mR, 0, g.nnames + 1);
	    MMarkSlots(&g, L, mL);
	    MMarkSlots(&g, R, mR);
	    if (mL[fSlot] && !mR[fSlot]) {
		aSide = 0;
	    } else if (mR[fSlot] && !mL[fSlot]) {
		aSide = 1;
	    }
	    for (j = 0; aSide >= 0 && j < total; j++) {
		if (slotOf[j] >= 0 && (aSide ? mR : mL)[slotOf[j]]) {
		    okA = 0;		/* A lit une variable de boucle */
		}
	    }
	    if (aSide >= 0 && okA && intOK
		    && g.n[aSide ? R : L].kind == MN_VAR
		    && g.n[aSide ? R : L].slot == fSlot
		    && (nd->kind == MN_ADD || nd->kind == MN_SUB
		    || nd->kind == MN_MUL) && MIType(&g, aSide ? L : R)) {
		/* en entiers : s op E, E par blocs */
		MPSubGet(pe, &g, aSide ? L : R, 1, &iE, &ownI);
		if (iE.maxDepth <= 32) {
		    intSplit = 1;
		    if (nd->kind == MN_ADD
			    && g.n[aSide ? L : R].kind == MN_VAR
			    && g.n[aSide ? L : R].slot != fSlot) {
			eSumSlot = g.n[aSide ? L : R].slot;	/* s + $v */
		    }
		}
	    }
	    if (aSide >= 0 && okA && (dblOK || intSplit)) {
		int dTyped = dblOK && TclTypeMDType(&g, aSide ? R : L) == 1
			&& TclTypeMDType(&g, aSide ? L : R) == 1;

		if (dTyped) {
		    MPSubGet(pe, &g, aSide ? R : L, 0, &dA, &ownA);
		    MPSubGet(pe, &g, aSide ? L : R, 0, &dE, &ownE);
		    dblSplit = (dA.maxDepth <= 32 && dE.maxDepth <= 32);
		}
		if (dblSplit || intSplit) {
		    split = blk = 1;
		    fSLeft = (aSide == 0);
		    fOp = (nd->kind == MN_ADD) ? MD_ADD
			    : (nd->kind == MN_SUB) ? MD_SUB
			    : (nd->kind == MN_MUL) ? MD_MUL
			    : (nd->kind == MN_DIV) ? MD_DIV
			    : (nd->kind == MN_POW) ? MD_POW : MD_F2;
		    fFn = nd->fn;
		    fAIsS = (g.n[aSide ? R : L].kind == MN_VAR
			    && g.n[aSide ? R : L].slot == fSlot);
		    /* A = c * s ou s * c, c constante ou valeur fixe : la
		     * multiplication faite telle quelle, dans le même ordre */
		    if (dA.nops == 3 && dA.ops[2].op == MD_MUL) {
			const MDOp *o0 = &dA.ops[0], *o1 = &dA.ops[1];

			if (o1->op == MD_VAR && o1->arg == fSlot
				&& (o0->op == MD_CONST || (o0->op == MD_VAR
				&& o0->arg != fSlot))) {
			    fAMul = 1;		/* c * s */
			    fC = (o0->op == MD_CONST) ? o0->k : vals[o0->arg].d;
			} else if (o0->op == MD_VAR && o0->arg == fSlot
				&& (o1->op == MD_CONST || (o1->op == MD_VAR
				&& o1->arg != fSlot))) {
			    fAMul = 2;		/* s * c */
			    fC = (o1->op == MD_CONST) ? o1->k : vals[o1->arg].d;
			}
		    }
		}
	    }
	    MAFree(&ma, mL);
	    MAFree(&ma, mR);
	}
    }
    if (blk) {
	dDepth = (dp.maxDepth > dE.maxDepth) ? dp.maxDepth : dE.maxDepth;
	iDepth = (mi.maxDepth > iE.maxDepth) ? mi.maxDepth : iE.maxDepth;
	icols = (Tcl_WideInt **) MAAlloc(&ma, g.nnames * sizeof(Tcl_WideInt *));
	imem = (Tcl_WideInt *) Tcl_Alloc(((size_t) g.nnames + iDepth + 1)
		* MD_BLK * sizeof(Tcl_WideInt));
	{
	    /* v18m : un bloc a au plus min(n, MD_BLK) éléments ; seules ces
	     * cases de chaque région sont lues (remettre les 256 à zéro
	     * coûtait plus que le calcul sur une liste courte) */
	    size_t bl = (size_t) ((n < MD_BLK) ? n : MD_BLK), r;

	    for (r = 0; r < (size_t) g.nnames + iDepth + 1; r++) {
		memset(imem + r * MD_BLK, 0, bl * sizeof(Tcl_WideInt));
	    }
	}
	for (i = 0; i < g.nnames; i++) {
	    icols[i] = NULL;
	}
	for (j = 0; j < total; j++) {
	    if (slotOf[j] >= 0) {
		icols[slotOf[j]] = imem + (size_t) slotOf[j] * MD_BLK;
	    }
	}
	bcols = (double **) MAAlloc(&ma, g.nnames * sizeof(double *));
	bmem = (double *) Tcl_Alloc(((size_t) g.nnames + dDepth + 1)
		* MD_BLK * sizeof(double));
	{
	    size_t bl = (size_t) ((n < MD_BLK) ? n : MD_BLK), r;

	    for (r = 0; r < (size_t) g.nnames + dDepth + 1; r++) {
		memset(bmem + r * MD_BLK, 0, bl * sizeof(double));
	    }
	}
	for (i = 0; i < g.nnames; i++) {
	    bcols[i] = NULL;
	}
	for (j = 0; j < total; j++) {
	    if (slotOf[j] >= 0) {
		bcols[slotOf[j]] = bmem + (size_t) slotOf[j] * MD_BLK;
	    }
	}
    }
    /*
     * s + $v sur une colonne d'entiers en cases (8, 16, 32 bits) : la somme
     * des n-1 premiers éléments d'un trait (le dernier passe par le chemin
     * général, qui pose les variables). Même résultat que l'ordre élément
     * par élément tant qu'aucune somme partielle ne dépasse 64 bits : non
     * signés, les sommes partielles vont de s à la somme finale ; signés,
     * |s| < 2^62 et moins de 2^30 éléments. Sinon le chemin par blocs.
     */
    if (split && intSplit && eSumSlot >= 0 && fIsNum && fNum.isD == 0
	    && n > 1) {
	Tcl_Size col = 0;

	for (k = 0; k < npairs; k++) {
	    const struct MapPair *pr = &pairs[k];
	    Tcl_Size jj;

	    for (jj = 0; jj < pr->nvars; jj++, col++) {
		if (slotOf[col] == eSumSlot && pr->nvars == 1
			&& pr->cdata != NULL && pr->ckind < 2
			&& pr->csize <= 4 && n - 1 < ((Tcl_Size) 1 << 30)) {
		    Tcl_WideInt sum = MapCellSum(pr->cdata, pr->cstride,
			    pr->ckind, pr->csize, n - 1), r;
		    Tcl_WideInt sw = fNum.w;
		    int safe = pr->ckind == 1 || (sw < ((Tcl_WideInt) 1 << 62)
			    && sw > -((Tcl_WideInt) 1 << 62));

		    if (safe && !__builtin_add_overflow(sw, sum, &r)) {
			fNum.w = r;
			fStale = 1;
			iStart = n - 1;
			rBlk += n - 1;	/* (la somme directe) */
		    }
		}
	    }
	}
    }
    for (i = iStart; i < n; i++) {
	MNum out;
	int ok = fast;
	Tcl_Size v = 0;

	while (nkeep > 0) {		/* les objets du tour précédent */
	    Tcl_DecrRefCount(keep[--nkeep]);
	}

	if (blk) {
	    if (i >= bEnd) {
		bStart = i;
		bEnd = (n - i > MD_BLK) ? i + MD_BLK : n;
		int dRun = split ? dblSplit : dblOK;
		int iRun = split ? intSplit : intOK;
		const double *bout = bmem
			+ ((size_t) g.nnames + dDepth) * MD_BLK;
		const Tcl_WideInt *iout = imem
			+ ((size_t) g.nnames + iDepth) * MD_BLK;
		int e, nb = (int) (bEnd - bStart), anyD = 0, anyI = 0;
		MNum *dst = num + bStart;

		TypeMapGather(pairs, npairs, slotOf, bcols,
			iRun ? icols : NULL, bStart, nb, bbad, ibad, asIs);
		if (dRun) {
		    TclTypeMDRunBlock(split ? &dE : &dp, bcols, vals, nb,
			    bmem + (size_t) g.nnames * MD_BLK, bbad,
			    (double *) bout);
		} else {
		    memset(bbad, 1, nb);
		}
		if (iRun && memchr(ibad, 0, nb) != NULL) {
		    /* (rien à faire si aucun élément n'est tout en entiers :
		     * des cases de flottants, par exemple) */
		    MIRunBlock(split ? &iE : &mi, icols, vals, nb,
			    imem + (size_t) g.nnames * MD_BLK, ibad,
			    (Tcl_WideInt *) iout);
		}
		/* tous rangés ; les marqués seront refaits un par un */
		for (e = 0; e < nb; e++) {
		    gbad[e] = bbad[e] && ibad[e];
		    rBlk += (!split && !gbad[e]);
		    if (!bbad[e]) {
			anyD = 1;
			if (!split) {
			    dst[e].isD = 1;
			    dst[e].d = bout[e];
			}
		    } else if (!ibad[e]) {
			anyI = 1;
			if (!split) {
			    dst[e].isD = 0;
			    dst[e].w = iout[e];
			}
		    }
		}
		bAllGood = (memchr(gbad, 1, nb) == NULL);
		if (anyD) {
		    allW = 0;		/* au moins un flottant */
		}
		if (anyI) {
		    allD = 0;		/* au moins un entier */
		}
	    }
	    if (split) {
		/* le cumul : s = A(s) op E[i], dans l'ordre */
		const double *bout = bmem
			+ ((size_t) g.nnames + dDepth) * MD_BLK;
		Tcl_Size i2 = i, lim = (bEnd < n - 1) ? bEnd : n - 1;

		/* en entiers : s op e, sur 64 bits, arrêt au dépassement */
		if (intSplit && fIsNum && fNum.isD == 0) {
		    const Tcl_WideInt *ie = imem
			    + ((size_t) g.nnames + iDepth) * MD_BLK - bStart;
		    Tcl_WideInt sw = fNum.w, r;

		    for (; i2 < lim && !ibad[i2 - bStart]; i2++) {
			if (!(fSLeft ? MIOp(fOp, sw, ie[i2], &r)
				: MIOp(fOp, ie[i2], sw, &r))) {
			    break;
			}
			sw = r;
		    }
		    if (i2 > i) {
			fNum.w = sw;
			fStale = 1;
		    }
		}
		/* les formes courantes en boucle serrée : mêmes opérations, même
		 * ordre, même refus d'un résultat non fini */
		if (dblSplit && i2 == i && fIsNum && fNum.isD == 1 && fSLeft
			&& (fOp == MD_ADD || fOp == MD_SUB || fOp == MD_MUL)
			&& (fAIsS || fAMul)) {
		    const double *eb = bout - bStart;
		    double sd = fNum.d, a, r;

		    for (; i2 < lim && !bbad[i2 - bStart]; i2++) {
			a = fAIsS ? sd : (fAMul == 1) ? fC * sd : sd * fC;
			r = (fOp == MD_ADD) ? a + eb[i2] : (fOp == MD_SUB)
				? a - eb[i2] : a * eb[i2];
			if (isnan(r) || isinf(r)
				|| (!fAIsS && (isnan(a) || isinf(a)))) {
			    break;
			}
			sd = r;
		    }
		    if (i2 > i) {
			fNum.d = sd;
			fStale = 1;
		    }
		}
		for (; dblSplit && i2 < bEnd && i2 != n - 1; i2++) {
		    double a, r;

		    if (bbad[i2 - bStart] || !fIsNum || fNum.isD != 1) {
			break;
		    }
		    if (fAIsS) {
			a = fNum.d;
		    } else {
			vals[fSlot] = fNum;
			if (!MDRun(&dA, vals, &a)) {
			    break;
			}
		    }
		    if (!(fSLeft ? MDCombine(fOp, fFn, a, bout[i2 - bStart], &r)
			    : MDCombine(fOp, fFn, bout[i2 - bStart], a, &r))) {
			break;
		    }
		    fNum.d = r;
		    fStale = 1;
		}
		if (i2 > i) {
		    rBlk += i2 - i;
		    i = i2 - 1;		/* faits ; le suivant reprend ici */
		    continue;
		}
		/* l'élément i par le chemin général */
	    } else if (bAllGood && bEnd != n) {
		i = bEnd - 1;		/* le bloc entier est fait */
		continue;
	    }
	    if (!split && !gbad[i - bStart] && i != n - 1) {
		Tcl_Size i2 = i + 1;	/* les suivants bons : sautés */

		while (i2 < bEnd && !gbad[i2 - bStart] && i2 != n - 1) {
		    i2++;
		}
		i = i2 - 1;
		continue;
	    }
	}

	/* les valeurs de l'élément i */
	for (k = 0; k < npairs; k++) {
	    Tcl_Obj *e;

	    if (pairs[k].cdata != NULL) {
		/* en cases : le nombre lu dans la case ; un objet seulement
		 * si l'élément passe par expr, ou pour le dernier */
		const unsigned char *c = pairs[k].cdata
			+ (size_t) i * pairs[k].cstride;
		MNum t;

		t.isD = (pairs[k].ckind == 2);
		if (t.isD) {
		    if (pairs[k].csize == 4) {
			float f;

			memcpy(&f, c, 4);
			t.d = f;
		    } else {
			memcpy(&t.d, c, 8);
		    }
		} else {
		    switch (pairs[k].csize) {
		    case 1:
			t.w = pairs[k].ckind ? (Tcl_WideInt) *(uint8_t *) c
				: (Tcl_WideInt) *(int8_t *) c;
			break;
		    case 2: {
			uint16_t u; int16_t s16;

			memcpy(&u, c, 2); memcpy(&s16, c, 2);
			t.w = pairs[k].ckind ? (Tcl_WideInt) u : s16;
			break;
		    }
		    case 4: {
			uint32_t u; int32_t s32;

			memcpy(&u, c, 4); memcpy(&s32, c, 4);
			t.w = pairs[k].ckind ? (Tcl_WideInt) u : s32;
			break;
		    }
		    default: {
			uint64_t u;

			memcpy(&u, c, 8);
			if (pairs[k].ckind && u > (uint64_t) WIDE_MAX) {
			    t.isD = -1;		/* trop grand : expr */
			}
			t.w = (Tcl_WideInt) u;
		    }
		    }
		}
		cnum[v] = t;
		lastVals[v++] = NULL;	/* fait à la demande */
		continue;
	    }
	    e = pairs[k].elems[i * pairs[k].estride];
	    if (pairs[k].nvars == 1) {
		cnum[v].isD = -2;	/* pas en cases */
		lastVals[v++] = e;
	    } else {
		Tcl_Obj **parts;
		Tcl_Size np;

		if (Tcl_ListObjGetElements(interp, MListContent(e), &np,
			&parts) != TCL_OK) {
		    rc = TCL_ERROR;
		    n = i;
		    goto loopdone;
		}
		for (j = 0; j < pairs[k].nvars; j++) {
		    cnum[v].isD = -2;
		    lastVals[v++] = (j < np) ? parts[j] : NULL;
		}
	    }
	}
	if (ok && fSlot >= 0) {
	    if (fIsNum) {
		vals[fSlot] = fNum;
	    } else {
		ok = 0;			/* s n'est pas un nombre : expr */
	    }
	}
	if (ok) {
	    for (v = 0; v < total; v++) {
		if (slotOf[v] < 0) {
		    continue;
		}
		if (cnum[v].isD >= 0) {
		    vals[slotOf[v]] = cnum[v];
		} else if (cnum[v].isD == -1
			|| !TclTypeMNumOf(lastVals[v], &vals[slotOf[v]])
			|| (asIs && !TclTypeMCanonText(lastVals[v]))) {
		    ok = 0;
		    break;
		}
	    }
	}
	if (i == n - 1) {
	    MAP_MATERIALIZE(i);		/* les variables après la commande */
	}
	if (ok && dp.ok) {
	    /* tout en flottants ? le programme postfixe */
	    int s2, allDv = 1;

	    for (s2 = 0; s2 < g.nnames; s2++) {
		allDv &= (vals[s2].isD == 1);
	    }
	    if (allDv) {
		out.isD = 1;
		if (MDRun(&dp, vals, &out.d)) {
		    rElt += !(blk && !split && i == n - 1 && !gbad[i - bStart]);
		    num[i] = out;
		    allW = 0;
		    if (fold != NULL) {
			fNum = out;
			fIsNum = fStale = 1;
		    }
		    continue;
		}
		ok = 0;			/* expr pour cet élément */
	    }
	}
	if (ok && TclTypeMEval(&g, root, vals, &out)) {
	    rElt += !(blk && !split && i == n - 1 && !gbad[i - bStart]);
	    num[i] = out;		/* un nombre, gardé tel quel */
	    allD &= out.isD;
	    allW &= !out.isD;
	    if (fold != NULL) {
		fNum = out;
		fIsNum = fStale = 1;
	    }
	} else {
	    /* par expr, les variables posées dans le cadre de l'appelant */
	    Tcl_Obj *r;

	    if (i != n - 1) {
		MAP_MATERIALIZE(i);
	    }

	    for (k = 0, v = 0; k < npairs; k++) {
		for (j = 0; j < pairs[k].nvars; j++, v++) {
		    if (Tcl_ObjSetVar2(interp, pairs[k].vars[j], NULL,
			    lastVals[v] ? MapLoopElem(&pairs[k], lastVals[v])
			    : Tcl_NewObj(), TCL_LEAVE_ERR_MSG) == NULL) {
			rc = TCL_ERROR;
			n = i;
			goto loopdone;
		    }
		}
	    }
	    if (fold != NULL) {
		/* s, à jour, pour expr */
		if (fStale) {
		    Tcl_DecrRefCount(fObj);
		    fObj = fNum.isD ? Tcl_NewDoubleObj(fNum.d)
			    : Tcl_NewWideIntObj(fNum.w);
		    Tcl_IncrRefCount(fObj);
		    fStale = 0;
		}
		if (Tcl_ObjSetVar2(interp, fold->name, NULL, fObj,
			TCL_LEAVE_ERR_MSG) == NULL) {
		    rc = TCL_ERROR;
		    n = i;
		    goto loopdone;
		}
	    }
	    rExpr++;
	    if (rep != NULL && rWhy == NULL && fast) {
		/* la première raison qui envoie un élément à expr */
		Tcl_Size v2 = 0, k2, j2;
		const char *nm = NULL;
		Tcl_Obj *val = NULL;

		for (k2 = 0; k2 < npairs && nm == NULL; k2++) {
		    for (j2 = 0; j2 < pairs[k2].nvars; j2++, v2++) {
			MNum t2;

			if (slotOf[v2] >= 0 && cnum[v2].isD < 0
				&& (lastVals[v2] == NULL
				|| !TclTypeMNumOf(lastVals[v2], &t2))) {
			    nm = Tcl_GetString(pairs[k2].vars[j2]);
			    val = lastVals[v2];
			    break;
			}
		    }
		}
		if (nm != NULL) {
		    rWhy = Tcl_ObjPrintf("element %" TCL_SIZE_MODIFIER "d: "
			    "%s = \"%.30s\" is not a number, by expr", i, nm,
			    val ? Tcl_GetString(val) : "");
		} else if (fSlot >= 0 && !fIsNum) {
		    rWhy = Tcl_ObjPrintf("element %" TCL_SIZE_MODIFIER "d: "
			    "the accumulator is not a number, by expr", i);
		} else {
		    rWhy = Tcl_ObjPrintf("element %" TCL_SIZE_MODIFIER "d: "
			    "not computable as a number (non-finite, "
			    "overflow...), by expr", i);
		}
		Tcl_IncrRefCount(rWhy);
	    }
	    if (Tcl_ExprObj(interp, body, &r) != TCL_OK) {
		Tcl_AppendObjToErrorInfo(interp, Tcl_ObjPrintf(
			"\n    (type map element %" TCL_SIZE_MODIFIER "d)", i));
		rc = TCL_ERROR;
		n = i;
		goto loopdone;
	    }
	    if (fold != NULL) {
		/* la nouvelle valeur de s (l'objet d'expr, tel quel) */
		MNum t;

		Tcl_DecrRefCount(fObj);
		fObj = r;		/* (la référence d'expr) */
		fStale = 0;
		fIsNum = !TclIsAnnotated(r) && TclTypeMNumOf(r, &t)
			&& !(asIs && !TclTypeMCanonText(r));
		if (fIsNum) {
		    fNum = t;
		}
		continue;
	    }
	    {
		MNum t;
		int isNum = !TclIsAnnotated(r) && TclTypeMNumOf(r, &t)
			&& TclHasInternalRep(r, t.isD ? &tclDoubleType
			: &tclIntType) && TclTypeMCanonText(r);	/* (v18n : un
						 * opérande rendu par expr
						 * garde son écriture) */

		if (isNum) {
		    num[i] = t;		/* un nombre pur : en cases aussi */
		    Tcl_DecrRefCount(r);
		} else {
		    if (res == NULL) {
			res = (Tcl_Obj **) Tcl_AttemptAlloc(
				((n > 0) ? n : 1) * sizeof(Tcl_Obj *));
			if (res == NULL) {
			    Tcl_DecrRefCount(r);
			    Tcl_SetObjResult(interp, Tcl_NewStringObj(
				    "type map: out of memory", -1));
			    rc = TCL_ERROR;
			    n = i;
			    goto loopdone;
			}
			memset(res, 0, ((n > 0) ? n : 1) * sizeof(Tcl_Obj *));
		    }
		    res[i] = r;		/* rendu avec une référence */
		    num[i].isD = -1;
		}
		allD &= isNum && t.isD;
		allW &= isNum && !t.isD;
	    }
	}
    }
  loopdone:
    rN = n;
    /* comme lmap : les variables gardent le dernier élément */
    if (rc == TCL_OK && n > 0) {
	Tcl_Size v = 0;

	for (k = 0; k < npairs; k++) {
	    for (j = 0; j < pairs[k].nvars; j++, v++) {
		if (Tcl_ObjSetVar2(interp, pairs[k].vars[j], NULL,
			lastVals[v] ? MapLoopElem(&pairs[k], lastVals[v])
			: Tcl_NewObj(), TCL_LEAVE_ERR_MSG) == NULL) {
		    rc = TCL_ERROR;
		    break;
		}
	    }
	    if (rc != TCL_OK) {
		break;
	    }
	}
    }
    if (fold != NULL) {
	if (rc == TCL_OK) {
	    if (fStale) {
		Tcl_DecrRefCount(fObj);
		fObj = fNum.isD ? Tcl_NewDoubleObj(fNum.d)
			: Tcl_NewWideIntObj(fNum.w);
		Tcl_IncrRefCount(fObj);
	    }
	    if (Tcl_ObjSetVar2(interp, fold->name, NULL, fObj,
		    TCL_LEAVE_ERR_MSG) == NULL) {
		rc = TCL_ERROR;
	    } else {
		Tcl_SetObjResult(interp, fObj);
	    }
	}
	goto results;
    }
    if (rc == TCL_OK && n > 0 && (allD || (allW && cellsOut))) {
	/* que des nombres d'un genre : une liste en cases, sans objets */
	const char *tn = allD ? "list.double" : "list.int(s,64)";
	TclType *lt = TclTypeParse(interp, tn, (Tcl_Size) strlen(tn));
	unsigned char *data;
	Tcl_Obj *cv = (lt != NULL) ? TclCompactNewAlways(lt, n, &data) : NULL;

	Tcl_ResetResult(interp);
	if (cv != NULL) {
	    if (allD) {
		for (i = 0; i < n; i++) {
		    memcpy(data + 8 * (size_t) i, &num[i].d, 8);
		}
	    } else {
		for (i = 0; i < n; i++) {
		    memcpy(data + 8 * (size_t) i, &num[i].w, 8);
		}
	    }
	    Tcl_SetObjResult(interp, TclNewAnnotatedOwn(cv,
		    TclTypeRefFor(interp, lt, -1)));
	    goto results;
	}
    }
    if (rc == TCL_OK) {
	if (res == NULL) {
	    res = (Tcl_Obj **) Tcl_Alloc(((n > 0) ? n : 1)
		    * sizeof(Tcl_Obj *));
	    memset(res, 0, ((n > 0) ? n : 1) * sizeof(Tcl_Obj *));
	}
	{
	    /*
	     * Petits entiers : un objet partagé par valeur (les octets, les
	     * compteurs) ; ailleurs, la valeur précédente si elle est égale.
	     * Les objets sont purs et sans texte : les partager ne change rien.
	     */
	    Tcl_Obj *small[MAP_SMALL_HI - MAP_SMALL_LO + 1];
	    Tcl_Obj *prev = NULL;
	    MNum pv;

	    memset(small, 0, sizeof(small));
	    pv.isD = -1;
	    pv.w = 0;
	    for (i = 0; i < n; i++) {
		if (res[i] != NULL) {
		    continue;
		}
		if (!num[i].isD && num[i].w >= MAP_SMALL_LO
			&& num[i].w <= MAP_SMALL_HI) {
		    Tcl_Obj **c = &small[num[i].w - MAP_SMALL_LO];

		    if (*c == NULL) {
			*c = Tcl_NewWideIntObj(num[i].w);
		    }
		    res[i] = *c;
		} else if (prev != NULL && pv.isD == num[i].isD
			&& (num[i].isD ? memcmp(&pv.d, &num[i].d, 8) == 0
			    : pv.w == num[i].w)) {
		    res[i] = prev;
		} else {
		    res[i] = num[i].isD ? Tcl_NewDoubleObj(num[i].d)
			    : Tcl_NewWideIntObj(num[i].w);
		    prev = res[i];
		    pv = num[i];
		}
		Tcl_IncrRefCount(res[i]);
	    }
	}
	resList = Tcl_NewListObj(n, res);
	if (n > 0 && (allD || allW)) {
	    const char *tn = allD ? "list.double" : "list.int";
	    TclType *lt = TclTypeParse(interp, tn, (Tcl_Size) strlen(tn));
	    Tcl_Obj *a = NULL;

	    if (lt != NULL) {
		Tcl_IncrRefCount(resList);
		a = TclNewAnnotated(interp, lt, -1, resList);
		Tcl_DecrRefCount(resList);
	    }

	    if (a != NULL) {
		resList = a;
	    }
	    Tcl_ResetResult(interp);
	}
	Tcl_SetObjResult(interp, resList);
    }
  results:
    if (rep != NULL) {
	/* v17y : ce que cette passe a fait */
	Tcl_Obj *desc;

	rep->elements = rN;
	if (rep->comp <= 0) {
	    Tcl_Obj *in = Tcl_NewListObj(0, NULL);
	    Tcl_Obj *vb;
	    Tcl_Obj *const *ve;
	    Tcl_Size vn, vs;

	    for (k = 0; k < npairs; k++) {
		for (j = 0; j < pairs[k].nvars; j++) {
		    Tcl_ListObjAppendElement(NULL, in, pairs[k].vars[j]);
		    Tcl_ListObjAppendElement(NULL, in, (pairs[k].nvars > 1)
			    ? Tcl_NewStringObj("objects (lists)", -1)
			    : RepInputKind(pairs[k].cdata, pairs[k].ckind,
			    pairs[k].csize, pairs[k].cstride,
			    pairs[k].estride, pairs[k].estride != 1
			    || TclObjViewInfo(MListContent(objv[3 + 2 * k]),
			    &vb, &ve, &vn, &vs)));
		}
	    }
	    RepSetObj(&rep->inputs, in);
	}
	if (!fast) {
	    desc = g.bad ? RepNotCompiled(interp, &g) : (rWhy != NULL
		    && strncmp(Tcl_GetString(rWhy), "expr:", 5) == 0)
		    ? rWhy : Tcl_NewStringObj("expr", -1);
	} else {
	    desc = Tcl_ObjPrintf("vectorized%s%s", dp.ok ? " double" : "",
		    mi.ok ? " int" : (dp.ok ? "" : " (scalar)"));
	}
	RepBody(rep, desc);
	if (rep->pass == NULL) {
	    rep->pass = (fold != NULL) ? "fold" : cellsOut ? "reduce"
		    : "column";
	}
	if (fast && !blk && n > 1 && !TclTypeVecEnv(VEC_ENV_NOBLOCK)) {
	    RepWhy(rep, Tcl_NewStringObj((fold != NULL)
		    ? "blocks: the fold does not split (s op E, E without s)"
		    : "blocks: the fixed values are neither all double nor "
		    "all int", -1));
	}
	if (rWhy != NULL && fast) {
	    RepWhy(rep, rWhy);
	}
	rep->blocks += rBlk;
	rep->elementwise += rElt;
	rep->expr += rExpr;
    }
    if (rWhy != NULL) {
	Tcl_DecrRefCount(rWhy);
    }
    if (res != NULL) {
	for (i = 0; i < n; i++) {
	    if (res[i] != NULL) {
		Tcl_DecrRefCount(res[i]);
	    }
	}
	Tcl_Free(res);
    }
    MAFree(&ma, num);
    MAFree(&ma, lastVals);
    MAFree(&ma, cnum);
    for (k = 0; k < nkeep; k++) {
	Tcl_DecrRefCount(keep[k]);
    }
    MAFree(&ma, keep);
    MAFree(&ma, slotOf);
    MAFree(&ma, vals);
    if (bcols != NULL) {
	MAFree(&ma, bcols);
	Tcl_Free(bmem);
    }
    if (fObj != NULL) {
	Tcl_DecrRefCount(fObj);
    }
    if (dA.ops && ownA) {
	Tcl_Free(dA.ops);
    }
    if (dE.ops && ownE) {
	Tcl_Free(dE.ops);
    }
    if (iE.ops && ownI) {
	Tcl_Free(iE.ops);
    }
    if (icols != NULL) {
	MAFree(&ma, icols);
	Tcl_Free(imem);
    }
    if (pe != NULL) {
	MPRelease(pe);	/* g, dp, mi : ceux du cache */
    }
  done:
    for (k = 0; k < npairs; k++) {
	Tcl_DecrRefCount(pairs[k].list);
	Tcl_DecrRefCount(pairs[k].varList);
    }
    MAFree(&ma, pairs);
    return rc;
}

/* comme lmap : les variables de boucle gardent le dernier élément */
static int
MapSetLastVars(Tcl_Interp *interp, const struct MapPair *pairs,
	Tcl_Size npairs, Tcl_Size n)
{
    Tcl_Size k;

    for (k = 0; k < npairs; k++) {
	Tcl_Obj *e = (pairs[k].cdata != NULL)
		? TclCompactElement(pairs[k].list, n - 1)
		: pairs[k].elems[(n - 1) * pairs[k].estride];

	e = MapLoopElem(&pairs[k], e);
	if (e == NULL) {
	    e = Tcl_NewObj();
	}
	Tcl_IncrRefCount(e);
	if (Tcl_ObjSetVar2(interp, pairs[k].varList, NULL, e, 0) == NULL) {
	    Tcl_DecrRefCount(e);
	    return TCL_ERROR;
	}
	Tcl_DecrRefCount(e);
    }
    return TCL_OK;
}

/*
 * v17x : un tuple en une passe. type map {x y} L {(A, B ...)} : les K
 * composantes lisent les mêmes colonnes ; chaque bloc est rassemblé une
 * fois et les K programmes flottants tournent dessus, chacun écrivant dans
 * sa colonne de sortie (list.double en cases). Seulement quand le
 * résultat est celui des K passes à l'identique : chaque composante dans
 * le programme flottant, les valeurs fixes des flottants, et aucun élément
 * marqué (un entier, un texte, un résultat non fini) ; sinon 0, sans rien
 * avoir changé, et le découpage habituel décide (ses messages, expr...).
 * av : objv[0], objv[1], puis les paires varList liste (sans le corps).
 * Rend 1 et K colonnes (avec une référence chacune) dans outCols.
 */
static int
MapTupleFast(Tcl_Interp *interp, Tcl_Size ac, Tcl_Obj *const av[],
	Tcl_Obj *const parts[], Tcl_Size K, Tcl_Obj **outCols,
	Tcl_Obj *sinkName, const char *sinkPath)
{
    void *sink = NULL;		/* -in : les cases de la cible */
    unsigned char *sdst[64];
    size_t sstep[64];
    double *tmp = NULL;
    struct MapPair *pairs = NULL;
    MProg *g = NULL;
    MDProg *dp = NULL;
    MNum **vals = NULL;
    double ***ccols = NULL, **gcols = NULL, *gmem = NULL, *scratch = NULL;
    unsigned char **outData = NULL;
    int *slotOf = NULL, maxDepth = 0, ok = 0;
    Tcl_Size npairs = 0, k, j, s, n = -1, i, built = 0;
    unsigned char bbad[MD_BLK], ibad[MD_BLK], cbad[MD_BLK];
    TclType *lt;
    MapRep *rep = CurRep();
    Tcl_Obj *why = NULL;		/* v17y : pourquoi pas en une passe */
    const char *swhy = NULL;
    int copied = 0;

#define MTF_FAIL(o) \
    do {								\
	if (rep != NULL && why == NULL) {				\
	    why = (o);							\
	    Tcl_IncrRefCount(why);					\
	}								\
	goto done;							\
    } while (0)

    if (K < 1 || K > 64 || ac < 4 || (ac % 2) != 0
	    || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || TclTypeVecEnv(VEC_ENV_NOBLOCK)
	    || TclTypeVecEnv(VEC_ENV_NOTUPLE)) {
	return 0;
    }
    /* les colonnes : une variable chacune (une varList de plusieurs noms
     * prend une liste d'autant de colonnes, comme TclTypeMapList) */
    for (k = 2; k < ac; k += 2) {
	Tcl_Size nv;

	if (MapSpecTyped(av[k])
		|| Tcl_ListObjLength(NULL, av[k], &nv) != TCL_OK || nv < 1) {
	    return 0;
	}
	npairs += nv;
    }
    pairs = (struct MapPair *) Tcl_Alloc(npairs * sizeof(struct MapPair));
    memset(pairs, 0, npairs * sizeof(struct MapPair));
    npairs = 0;
    for (k = 2; k < ac; k += 2) {
	Tcl_Obj **vv, **cv, *one = av[k + 1];
	Tcl_Size nv, nc;

	Tcl_ListObjGetElements(NULL, av[k], &nv, &vv);
	if (nv > 1 && (Tcl_ListObjGetElements(NULL, MListContent(av[k + 1]),
		&nc, &cv) != TCL_OK || nc != nv)) {
	    MTF_FAIL(Tcl_ObjPrintf("{%s} needs as many columns",
		    Tcl_GetString(av[k])));
	}
	for (j = 0; j < nv; j++) {
	    struct MapPair *pr = &pairs[npairs];
	    Tcl_Obj *lo = MListContent((nv > 1) ? cv[j] : one), *vbase;
	    Tcl_Obj *const *vel;
	    Tcl_Size vn, vst;

	    pr->nvars = 1;
	    pr->estride = 1;
	    pr->coll = (nv > 1) ? cv[j] : one;
	    if (TclObjViewInfo(lo, &vbase, &vel, &vn, &vst)) {
		pr->list = vbase;
		pr->elems = (Tcl_Obj **) vel;
		pr->len = vn;
		pr->estride = vst;
	    } else if (TclCompactScalarInfo(lo, &pr->len, &pr->cdata,
		    &pr->cstride, &pr->ckind, &pr->csize)) {
		pr->list = lo;
	    } else if (TclHasInternalRep(lo, &tclListType)) {
		pr->list = lo;
		Tcl_ListObjGetElements(NULL, lo, &pr->len, &pr->elems);
	    } else {
		MTF_FAIL(Tcl_ObjPrintf("input %s is not a list yet",
			Tcl_GetString(vv[j])));
	    }
	    if (pr->cdata != NULL && pr->ckind != 2) {
		MTF_FAIL(Tcl_ObjPrintf("input %s is in integer cells",
			Tcl_GetString(vv[j])));
	    }
	    Tcl_IncrRefCount(pr->list);
	    pr->varList = vv[j];
	    Tcl_IncrRefCount(pr->varList);
	    pr->vars = &pr->varList;
	    npairs++;
	    if (n >= 0 && pr->len != n) {
		MTF_FAIL(Tcl_NewStringObj("the lists have different lengths",
			-1));
	    }
	    n = pr->len;
	}
    }
    if (n < 2) {
	MTF_FAIL(Tcl_NewStringObj("fewer than 2 elements", -1));
    }
    /* les K programmes */
    g = (MProg *) Tcl_Alloc(K * sizeof(MProg));
    dp = (MDProg *) Tcl_Alloc(K * sizeof(MDProg));
    vals = (MNum **) Tcl_Alloc(K * sizeof(MNum *));
    ccols = (double ***) Tcl_Alloc(K * sizeof(double **));
    memset(g, 0, K * sizeof(MProg));
    memset(dp, 0, K * sizeof(MDProg));
    memset(vals, 0, K * sizeof(MNum *));
    memset(ccols, 0, K * sizeof(double **));
    slotOf = (int *) Tcl_Alloc(npairs * sizeof(int));
    for (k = 0; k < npairs; k++) {
	slotOf[k] = -1;
    }
    for (j = 0; j < K; j++) {
	int root;

	root = TclTypeMParse(&g[j], Tcl_GetString(parts[j]), 0);
	if (g[j].bad || TclTypeMDType(&g[j], root) != 1) {
	    if (rep != NULL && why == NULL && g[j].bad) {
		Tcl_Obj *nc = RepNotCompiled(interp, &g[j]);

		Tcl_IncrRefCount(nc);
		why = Tcl_ObjPrintf("component %" TCL_SIZE_MODIFIER "d: %s", j,
			Tcl_GetString(nc));
		Tcl_IncrRefCount(why);
		Tcl_DecrRefCount(nc);
	    }
	    MTF_FAIL(Tcl_ObjPrintf("component %" TCL_SIZE_MODIFIER "d is not "
		    "a double expression", j));
	}
	TclTypeMDCompile(&g[j], root, &dp[j]);
	if (dp[j].maxDepth > 32) {
	    MTF_FAIL(Tcl_ObjPrintf("component %" TCL_SIZE_MODIFIER "d is too "
		    "deep", j));
	}
	if (dp[j].maxDepth > maxDepth) {
	    maxDepth = dp[j].maxDepth;
	}
	vals[j] = (MNum *) Tcl_Alloc((g[j].nnames + 1) * sizeof(MNum));
	ccols[j] = (double **) Tcl_Alloc((g[j].nnames + 1) * sizeof(double *));
	for (s = 0; s < g[j].nnames; s++) {
	    Tcl_Size l;
	    const char *nm = Tcl_GetStringFromObj(g[j].names[s], &l);
	    Tcl_Size last = -1;

	    for (k = 0; k < npairs; k++) {
		Tcl_Size l2;
		const char *t = Tcl_GetStringFromObj(pairs[k].varList, &l2);

		if (l == l2 && memcmp(nm, t, l) == 0) {
		    last = k;		/* (la dernière l'emporte) */
		}
	    }
	    ccols[j][s] = NULL;
	    if (last >= 0) {
		slotOf[last] = (int) last;
		ccols[j][s] = (double *) (intptr_t) (last + 1);	/* (après) */
	    } else {
		/* une valeur fixe : un flottant, lu une fois */
		Tcl_Obj *o = Tcl_ObjGetVar2(interp, g[j].names[s], NULL, 0);

		if (o == NULL || !TclTypeMNumOf(o, &vals[j][s])
			|| vals[j][s].isD != 1) {
		    MTF_FAIL(Tcl_ObjPrintf("variable %s is not a double",
			    Tcl_GetString(g[j].names[s])));
		}
	    }
	}
    }
    /* les colonnes rassemblées (une par variable lue) et les sorties */
    gcols = (double **) Tcl_Alloc(npairs * sizeof(double *));
    gmem = (double *) Tcl_Alloc((size_t) npairs * MD_BLK * sizeof(double));
    scratch = (double *) Tcl_Alloc(((size_t) maxDepth + 1) * MD_BLK
	    * sizeof(double));
    for (k = 0; k < npairs; k++) {
	gcols[k] = (slotOf[k] >= 0) ? gmem + (size_t) k * MD_BLK : NULL;
    }
    for (j = 0; j < K; j++) {
	for (s = 0; s < g[j].nnames; s++) {
	    if (ccols[j][s] != NULL) {
		ccols[j][s] = gcols[(intptr_t) ccols[j][s] - 1];
	    }
	}
    }
    if (sinkName != NULL) {
	/* -in : les variables d'abord (le dernier élément, connu), puis les
	 * cases neuves de la cible, écrites bloc par bloc */
	if (MapSetLastVars(interp, pairs, npairs, n) != TCL_OK) {
	    MTF_FAIL(Tcl_NewStringObj("a loop variable cannot be set", -1));
	}
	sink = TclTypePathCellsBegin(interp, sinkName, sinkPath, K, n, sdst,
		sstep, &swhy, &copied);
	if (sink == NULL) {
	    MTF_FAIL(Tcl_ObjPrintf("target: %s", swhy ? swhy : "?"));
	}
	tmp = (double *) Tcl_Alloc(MD_BLK * sizeof(double));
	goto pass;
    }
    lt = TclTypeParse(interp, "list.double", 11);
    if (lt == NULL) {
	Tcl_ResetResult(interp);
	goto done;
    }
    outData = (unsigned char **) Tcl_Alloc(K * sizeof(unsigned char *));
    for (j = 0; j < K; j++) {
	Tcl_Obj *cv = TclCompactNewAlways(lt, n, &outData[j]);

	if (cv == NULL || ((uintptr_t) outData[j] % sizeof(double)) != 0) {
	    if (cv != NULL) {
		Tcl_IncrRefCount(cv);
		Tcl_DecrRefCount(cv);
	    }
	    goto done;
	}
	outCols[j] = TclNewAnnotatedOwn(cv, TclTypeRefFor(interp, lt, -1));
	Tcl_IncrRefCount(outCols[j]);
	built++;
    }
    /* la passe : un rassemblement par bloc, K programmes dessus */
  pass:
    for (i = 0; i < n; i += MD_BLK) {
	int nb = (n - i > MD_BLK) ? MD_BLK : (int) (n - i);

	TypeMapGather(pairs, npairs, slotOf, gcols, NULL, i, nb, bbad, ibad,
		0);			/* (des cases : écrites comme des
					 * résultats) */
	if (memchr(bbad, 1, nb) != NULL) {
	    MTF_FAIL(Tcl_ObjPrintf("element %" TCL_SIZE_MODIFIER "d is not a "
		    "double in every input", i + (Tcl_Size) ((unsigned char *)
		    memchr(bbad, 1, nb) - bbad)));
	}
	for (j = 0; j < K; j++) {
	    memset(cbad, 0, nb);
	    TclTypeMDRunBlock(&dp[j], ccols[j], vals[j], nb, scratch, cbad,
		    sink ? tmp : (double *) outData[j] + i);
	    if (memchr(cbad, 1, nb) != NULL) {
		MTF_FAIL(Tcl_ObjPrintf("component %" TCL_SIZE_MODIFIER "d, "
			"element %" TCL_SIZE_MODIFIER "d: not a finite double",
			j, i + (Tcl_Size) ((unsigned char *)
			memchr(cbad, 1, nb) - cbad)));
	    }
	    if (sink != NULL) {
		/* à son pas dans la cible */
		unsigned char *d = sdst[j] + (size_t) i * sstep[j];
		size_t st = sstep[j];
		int e;

		if (st == 8) {
		    memcpy(d, tmp, (size_t) nb * 8);
		} else if (((uintptr_t) d % 8) == 0) {
		    double *dd = (double *) d;
		    size_t s8 = st / 8;

		    for (e = 0; e < nb; e++) {
			dd[(size_t) e * s8] = tmp[e];
		    }
		} else {
		    for (e = 0; e < nb; e++) {
			memcpy(d + (size_t) e * st, &tmp[e], 8);
		    }
		}
	    }
	}
    }
    if (sink != NULL) {
	TclTypePathCellsEnd(sink, 1);	/* installée */
	sink = NULL;
	ok = 1;
	if (rep != NULL) {
	    RepSetObj(&rep->write, Tcl_NewStringObj(copied
		    ? "direct (copied first)" : "direct", -1));
	}
	goto done;
    }
    /* comme lmap : les variables gardent le dernier élément */
    if (MapSetLastVars(interp, pairs, npairs, n) != TCL_OK) {
	MTF_FAIL(Tcl_NewStringObj("a loop variable cannot be set", -1));
    }
    ok = 1;
  done:
#undef MTF_FAIL
    if (rep != NULL) {
	if (ok) {
	    Tcl_Obj *in = Tcl_NewListObj(0, NULL);
	    int c0 = rep->comp;

	    for (k = 0; k < npairs; k++) {
		Tcl_ListObjAppendElement(NULL, in, pairs[k].varList);
		Tcl_ListObjAppendElement(NULL, in, RepInputKind(pairs[k].cdata,
			pairs[k].ckind, pairs[k].csize, pairs[k].cstride,
			pairs[k].estride, pairs[k].elems != NULL
			&& pairs[k].estride != 1));
	    }
	    if (c0 <= 0) {
		RepSetObj(&rep->inputs, in);
	    } else {
		Tcl_IncrRefCount(in);
		Tcl_DecrRefCount(in);
	    }
	    rep->elements = n;
	    for (j = 0; j < K; j++) {
		rep->comp = (K > 1) ? (int) j : c0;
		RepBody(rep, Tcl_NewStringObj("vectorized double", -1));
	    }
	    rep->comp = c0;
	    rep->blocks += (Tcl_WideInt) n * K;
	    if (rep->pass == NULL || K > 1 || sinkName != NULL) {
		rep->pass = (K > 1) ? "single" : (rep->pass ? rep->pass
			: "column");
	    }
	} else if (why != NULL && (K > 1 || sinkName != NULL)) {
	    RepWhy(rep, Tcl_ObjPrintf("%s: %s", (sinkName != NULL)
		    ? "direct write" : "single pass", Tcl_GetString(why)));
	}
    }
    if (why != NULL) {
	Tcl_DecrRefCount(why);
    }
    if (sink != NULL) {
	TclTypePathCellsEnd(sink, 0);	/* abandonnée : rien n'a changé */
    }
    if (tmp != NULL) {
	Tcl_Free(tmp);
    }
    if (!ok) {
	for (j = 0; j < built; j++) {
	    Tcl_DecrRefCount(outCols[j]);
	    outCols[j] = NULL;
	}
    }
    if (outData != NULL) {
	Tcl_Free(outData);
    }
    if (gcols != NULL) {
	Tcl_Free(gcols);
	Tcl_Free(gmem);
	Tcl_Free(scratch);
    }
    if (g != NULL) {
	for (j = 0; j < K; j++) {
	    TclTypeMProgFree(&g[j]);
	    if (dp[j].ops) {
		Tcl_Free(dp[j].ops);
	    }
	    if (vals[j]) {
		Tcl_Free(vals[j]);
	    }
	    if (ccols[j]) {
		Tcl_Free(ccols[j]);
	    }
	}
	Tcl_Free(g);
	Tcl_Free(dp);
	Tcl_Free(vals);
	Tcl_Free(ccols);
    }
    if (slotOf != NULL) {
	Tcl_Free(slotOf);
    }
    for (k = 0; k < npairs; k++) {
	Tcl_DecrRefCount(pairs[k].list);
	Tcl_DecrRefCount(pairs[k].varList);
    }
    if (pairs != NULL) {
	Tcl_Free(pairs);
    }
    return ok;
}
