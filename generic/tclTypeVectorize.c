/*
 * tclTypeVectorize.c --
 *
 *	Les boucles vectorisées : registre des voies, voie des corps, profils
 *	des expressions et des scripts, indices affines, boucles imbriquées,
 *	« for » compté, « vecfor », « vecloop ». TIP « Optimisations ».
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

static void VecNestFreeAny(void *p);
static int VecNestForm(Tcl_Interp *interp, const char *body, Tcl_Size len);
static TclVecEachloopProc VecNestLoop;
/*
 * 24/11 (v17r) : les boucles vectorisables. foreach et lmap demandent au
 * registre, à chaque appel, si une entrée sait faire cet appel-là ; une
 * entrée rend TCL_CONTINUE si elle ne sait pas (la boucle ordinaire suit),
 * sinon son résultat. Les entrées sont essayées par priorité décroissante.
 * L'entrée intégrée s'appuie sur type map : elle n'accepte que ce qu'elle
 * fait à l'identique de la boucle.
 */
typedef struct VecEntry {
    const char *name;
    TclVecEachloopProc *proc;
    int priority;
} VecEntry;

static VecEntry vecReg[16];
static int nVec = 0;
TCL_DECLARE_MUTEX(vecMutex)

int
TclVecRegister(const char *name, TclVecEachloopProc *proc, int priority)
{
    int k, j;

    Tcl_MutexLock(&vecMutex);
    for (k = 0; k < nVec; k++) {
	if (strcmp(vecReg[k].name, name) == 0) {
	    vecReg[k].proc = proc;	/* (remplace) */
	    vecReg[k].priority = priority;
	    Tcl_MutexUnlock(&vecMutex);
	    return TCL_OK;
	}
    }
    if (nVec == 16) {
	Tcl_MutexUnlock(&vecMutex);
	return TCL_ERROR;
    }
    for (k = 0; k < nVec && vecReg[k].priority >= priority; k++) {
    }
    for (j = nVec; j > k; j--) {
	vecReg[j] = vecReg[j - 1];
    }
    vecReg[k].name = name;
    vecReg[k].proc = proc;
    vecReg[k].priority = priority;
    nVec++;
    Tcl_MutexUnlock(&vecMutex);
    return TCL_OK;
}

static TclVecEachloopProc VecTypeMap;
static TclVecEachloopProc VecScriptLoop;	/* v18l */
static void VecLastSet(Tcl_Interp *interp, const char *name);
static const char *VecLastTake(Tcl_Interp *interp);

int
TclVecEachloop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    int k, rc;
    static int init = 0;

    if (!init) {
	TclVecRegister("graph", TclTypeVecGraphLoop, 3);	/* v18n, d'abord */
	TclVecRegister("procs", TclTypeVecProcLoop, 2);	/* v18m */
	TclVecRegister("nest", VecNestLoop, 1);	/* v18m, avant typemap */
	TclVecRegister("typemap", VecTypeMap, 0);
	TclVecRegister("script", VecScriptLoop, -1);	/* après typemap */
	init = 1;
    }
    for (k = 0; k < nVec; k++) {
	rc = vecReg[k].proc(interp, isLmap, objc, objv);
	if (rc != TCL_CONTINUE) {
	    if (rc == TCL_OK) {
		VecLastSet(interp, vecReg[k].name);
	    }
	    return rc;
	}
    }
    return TCL_CONTINUE;
}

/* v18n : ::tcl::unsupported::veclast : la voie qui a fait la dernière
 * boucle vectorisée (graph, procs, nest, typemap, script), ou "" ; oubliée
 * après lecture */
int
TclTypeVecLastObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    const char *last;

    if (objc != 1) {
	Tcl_WrongNumArgs(interp, 1, objv, NULL);
	return TCL_ERROR;
    }
    last = VecLastTake(interp);
    Tcl_SetObjResult(interp, Tcl_NewStringObj(last ? last : "", -1));
    return TCL_OK;
}

/* le noeud rend-il toujours une valeur neuve (un calcul), jamais un de
 * ses opérandes tel quel ($x, ?:, min, max, abs, int, double, +x) ? */
int
TclTypeMFresh(const MProg *g, int i)
{
    const MNode *nd = &g->n[i];

    switch (nd->kind) {
    case MN_POS:
	return TclTypeMFresh(g, nd->a);	/* (des parenthèses, ou +x) */
    case MN_VAR: case MN_CONST: case MN_COND:
	return 0;
    case MN_FUNC:
	return !(nd->fn == MF_ABS || nd->fn == MF_DOUBLE || nd->fn == MF_INT
		|| nd->fn == MF_MIN || nd->fn == MF_MAX || nd->fn == MF_ROUND);
    default:
	return 1;
    }
}

/*
 * v18m : les interrupteurs TCL_TYPE_NO… relus seulement quand
 * l'environnement change (TclEnvEpoch avance à chaque écriture de env) :
 * getenv parcourt tout l'environnement, à chaque boucle sinon.
 */

int
TclTypeVecEnv(int which)
{
    static size_t epoch = (size_t) -1;
    static int flags = 0;

    if (epoch != TclEnvEpoch) {
	int f = 0;

	f |= (getenv("TCL_TYPE_NOVECLOOP") != NULL) ? VEC_ENV_NOVECLOOP : 0;
	f |= (getenv("TCL_TYPE_NOSCRIPTLOOP") != NULL) ? VEC_ENV_NOSCRIPTLOOP
		: 0;
	f |= (getenv("TCL_TYPE_NOBLOCK") != NULL) ? VEC_ENV_NOBLOCK : 0;
	f |= (getenv("TCL_TYPE_NOTUPLE") != NULL) ? VEC_ENV_NOTUPLE : 0;
	f |= (getenv("TCL_TYPE_NOSTRAIGHT") != NULL) ? VEC_ENV_NOSTRAIGHT : 0;
	f |= (getenv("TCL_TYPE_NOLINEAR") != NULL) ? VEC_ENV_NOLINEAR : 0;
	f |= (getenv("TCL_TYPE_NONEST") != NULL) ? VEC_ENV_NONEST : 0;
	f |= (getenv("TCL_TYPE_NOGRAPH") != NULL) ? VEC_ENV_NOGRAPH : 0;
	flags = f;
	epoch = TclEnvEpoch;
    }
    return (flags & which) != 0;
}

static int MapExprPure(const char *text, int *freshPtr);

/* v18l : le verdict de l'analyseur de type map sur un texte (le profil
 * d'expr le donne à côté du sien, pour les comparer) */
int
TclMapExprPure(const char *text)
{
    return MapExprPure(text, NULL);
}

/* v18l : une fonction de l'évaluateur compilé (le profil d'expr) */
int
TclMapFuncKnown(const char *name, Tcl_Size len)
{
    int k;

    for (k = 0; tclTypeMapFuncs[k].name != NULL; k++) {
	if ((Tcl_Size) strlen(tclTypeMapFuncs[k].name) == len
		&& memcmp(tclTypeMapFuncs[k].name, name, len) == 0) {
	    return 1;
	}
    }
    return 0;
}

/* le texte est-il une expression pure (le sous-ensemble compilé) ? Et rend-
 * elle toujours une valeur neuve (*freshPtr) ? */
static int
MapExprPure(const char *text, int *freshPtr)
{
    MProg g;
    int ok, root;

    memset(&g, 0, sizeof(g));
    root = TclTypeMParse(&g, text, 0);
    ok = !g.bad;
    if (freshPtr != NULL) {
	*freshPtr = ok && root >= 0 && TclTypeMFresh(&g, root);
    }
    TclTypeMProgFree(&g);
    return ok;
}

/* une commande du nom donné, telle qu'elle est résolue ici, est-elle la
 * commande intégrée ? */
static int
VecBuiltin(Tcl_Interp *interp, const char *name, Tcl_ObjCmdProc *proc)
{
    Tcl_CmdInfo info;

    return Tcl_GetCommandInfo(interp, name, &info) && info.objProc == proc;
}

/* le mot d'un jeton : son texte s'il est simple (un seul jeton texte, en
 * accolades ou nu) ; NULL sinon */
static Tcl_Obj *
VecSimpleWord(Tcl_Token *t, int *braced)
{
    if (t->type != TCL_TOKEN_SIMPLE_WORD || t->numComponents != 1) {
	return NULL;
    }
    *braced = (t->start[0] == '{');
    return Tcl_NewStringObj(t[1].start, t[1].size);
}

/*
 * v18l, étape 2 : chaque commande rend le diagnostic de sa vectorisabilité.
 * Un script (un corps de boucle) est traduit, commande par commande, en
 * une expression de la TIP 759 équivalente, que le profil d'expr analyse :
 *
 *   set v [expr {E}]      v = (E)          set v $w     v = $w
 *   incr v ?N?            v = $v + (N)     (v entier : relevé)
 *   expr {E}  ou  (E)     (E)
 *   if {c} {B} ?elseif {c2} {B2}? ?else {B3}?
 *                         (c) ? (B') : ((c2) ? (B2') : (B3'))
 *   lappend L W...        une collecte : L relevée, les W comptés comme lus
 *
 * Une commande est reconnue par sa procédure C (une commande redéfinie
 * n'a plus de profil) ; toute autre commande rend le script impur, avec
 * sa raison. Une table à part, indexée par la procédure C, sans toucher la
 * structure Command : une extension pourra y inscrire les siennes.
 */
typedef struct ScriptProf {
    Tcl_DString ex;		/* l'expression équivalente */
    int n;			/* instructions écrites */
    const char *why;		/* la première raison d'impureté */
    Tcl_Obj *whyCmd;		/* la commande en cause */
    Tcl_Obj *collects;		/* listes collectées (lappend) */
    Tcl_Obj *integers;		/* variables d'incr : entières */
    Tcl_Obj *paths;		/* v18m : {vecP0 {a x} …} */
    int depth;
} ScriptProf;

typedef int (CmdProfileProc)(Tcl_Interp *interp, Tcl_Parse *parse,
	ScriptProf *sp);

static int ScriptProfileInto(Tcl_Interp *interp, const char *script,
	Tcl_Size len, ScriptProf *sp);

static void
SpImpure(ScriptProf *sp, const char *why, const char *cmd, Tcl_Size len)
{
    if (sp->why == NULL) {
	sp->why = why;
	if (cmd != NULL) {
	    sp->whyCmd = Tcl_NewStringObj(cmd, len);
	    Tcl_IncrRefCount(sp->whyCmd);
	}
    }
}

static void
SpStatement(ScriptProf *sp)
{
    if (sp->n++ > 0) {
	Tcl_DStringAppend(&sp->ex, "; ", 2);
    }
}

/* the i-th word token of a parsed command */
static Tcl_Token *
SpWord(Tcl_Parse *parse, int i)
{
    Tcl_Token *t = parse->tokenPtr;
    int k;

    for (k = 0; k < i; k++) {
	t += t->numComponents + 1;
    }
    return t;
}

/* a literal word (braced or bare, no substitution): its text */
static int
SpLiteral(Tcl_Token *t, const char **sPtr, Tcl_Size *lenPtr)
{
    if (t->type != TCL_TOKEN_SIMPLE_WORD) {
	return 0;
    }
    *sPtr = t[1].start;
    *lenPtr = t[1].size;
    return 1;
}

/*
 * A value word, as an expression operand: [expr {E}] -> (E), $v -> $v, a
 * number -> itself. 0: none of these.
 */
/*
 * v18m, étape 3 : un indice affine. Une forme linéaire en variables
 * entières, Σ coef·$v + c, éventuellement modulo un entier écrit ou une
 * variable (au plus haut niveau seulement). Écrite comme lindex l'accepte :
 * $v, $v+K, $v-K, ou [expr {E}] / [(E)] avec E fait d'entiers, de $v, de
 * + - *, de parenthèses et d'un % final. Un produit de deux termes non
 * constants n'est pas affine.
 */
static int VecPlainName(const char *p, Tcl_Size n);
static int VecListHas(Tcl_Obj *list, Tcl_Obj *name);

typedef struct VecLin {		/* une forme linéaire en cours */
    int nv;
    char *name[VEC_IDX_MAXV];
    Tcl_WideInt coef[VEC_IDX_MAXV];
    Tcl_WideInt c;
} VecLin;

typedef struct VecIdxParser {
    const char *p, *end;
    int bad;
} VecIdxParser;

static void
VecLinFree(VecLin *l)
{
    int k;

    for (k = 0; k < l->nv; k++) {
	Tcl_Free(l->name[k]);
    }
    l->nv = 0;
}

static void
VipSkip(VecIdxParser *ip)
{
    while (ip->p < ip->end && isspace(UCHAR(*ip->p))) {
	ip->p++;
    }
}

/* r += m·a (linéaire), sans dépassement */
static int
VecLinAdd(VecLin *r, const VecLin *a, Tcl_WideInt m)
{
    int k, j;
    Tcl_WideInt t;

    if (__builtin_mul_overflow(a->c, m, &t)
	    || __builtin_add_overflow(r->c, t, &r->c)) {
	return 0;
    }
    for (k = 0; k < a->nv; k++) {
	for (j = 0; j < r->nv; j++) {
	    if (strcmp(r->name[j], a->name[k]) == 0) {
		break;
	    }
	}
	if (j == r->nv) {
	    if (r->nv == VEC_IDX_MAXV) {
		return 0;
	    }
	    r->name[j] = (char *) Tcl_Alloc(strlen(a->name[k]) + 1);
	    strcpy(r->name[j], a->name[k]);
	    r->coef[j] = 0;
	    r->nv++;
	}
	if (__builtin_mul_overflow(a->coef[k], m, &t)
		|| __builtin_add_overflow(r->coef[j], t, &r->coef[j])) {
	    return 0;
	}
    }
    return 1;
}

static int VipSum(VecIdxParser *ip, VecLin *out);

static int
VipFactor(VecIdxParser *ip, VecLin *out)
{
    memset(out, 0, sizeof(*out));
    VipSkip(ip);
    if (ip->p >= ip->end) {
	return 0;
    }
    if (*ip->p == '-' || *ip->p == '+') {
	int neg = (*ip->p == '-');
	VecLin f;

	ip->p++;
	if (!VipFactor(ip, &f)) {
	    return 0;
	}
	if (!VecLinAdd(out, &f, neg ? -1 : 1)) {
	    VecLinFree(&f);
	    return 0;
	}
	VecLinFree(&f);
	return 1;
    }
    if (*ip->p == '(') {
	ip->p++;
	if (!VipSum(ip, out)) {
	    return 0;
	}
	VipSkip(ip);
	if (ip->p >= ip->end || *ip->p != ')') {
	    VecLinFree(out);
	    return 0;
	}
	ip->p++;
	return 1;
    }
    if (isdigit(UCHAR(*ip->p))) {
	Tcl_WideInt v = 0;

	if (*ip->p == '0' && ip->p + 1 < ip->end && isdigit(UCHAR(ip->p[1]))) {
	    return 0;			/* (pas d'octal ambigu) */
	}
	while (ip->p < ip->end && isdigit(UCHAR(*ip->p))) {
	    if (__builtin_mul_overflow(v, 10, &v)
		    || __builtin_add_overflow(v, *ip->p - '0', &v)) {
		return 0;
	    }
	    ip->p++;
	}
	if (ip->p < ip->end && (isalpha(UCHAR(*ip->p)) || *ip->p == '.')) {
	    return 0;			/* 1.5, 0x10, 1e3 */
	}
	out->c = v;
	return 1;
    }
    if (*ip->p == '$') {
	const char *q = ++ip->p;

	while (ip->p < ip->end && (isalnum(UCHAR(*ip->p)) || *ip->p == '_')) {
	    ip->p++;
	}
	if (ip->p == q || (ip->p < ip->end && *ip->p == '(')) {
	    return 0;
	}
	out->name[0] = (char *) Tcl_Alloc(ip->p - q + 1);
	memcpy(out->name[0], q, ip->p - q);
	out->name[0][ip->p - q] = '\0';
	out->coef[0] = 1;
	out->nv = 1;
	return 1;
    }
    return 0;
}

static int
VipTerm(VecIdxParser *ip, VecLin *out)
{
    if (!VipFactor(ip, out)) {
	return 0;
    }
    while (1) {
	VecLin f, r;

	VipSkip(ip);
	if (ip->p >= ip->end || *ip->p != '*' || (ip->p + 1 < ip->end
		&& ip->p[1] == '*')) {
	    return 1;
	}
	ip->p++;
	if (!VipFactor(ip, &f)) {
	    VecLinFree(out);
	    return 0;
	}
	memset(&r, 0, sizeof(r));
	/* un des deux doit être constant */
	if (out->nv == 0) {
	    if (!VecLinAdd(&r, &f, out->c)) {
		VecLinFree(&f);
		VecLinFree(&r);
		return 0;
	    }
	} else if (f.nv == 0) {
	    if (!VecLinAdd(&r, out, f.c)) {
		VecLinFree(&f);
		VecLinFree(&r);
		VecLinFree(out);
		return 0;
	    }
	} else {
	    VecLinFree(&f);
	    VecLinFree(out);
	    return 0;			/* $i*$j : pas affine */
	}
	VecLinFree(&f);
	VecLinFree(out);
	*out = r;
    }
}

static int
VipSum(VecIdxParser *ip, VecLin *out)
{
    if (!VipTerm(ip, out)) {
	return 0;
    }
    while (1) {
	VecLin t;
	int neg;

	VipSkip(ip);
	if (ip->p >= ip->end || (*ip->p != '+' && *ip->p != '-')) {
	    return 1;
	}
	neg = (*ip->p == '-');
	ip->p++;
	if (!VipTerm(ip, &t)) {
	    VecLinFree(out);
	    return 0;
	}
	if (!VecLinAdd(out, &t, neg ? -1 : 1)) {
	    VecLinFree(&t);
	    VecLinFree(out);
	    return 0;
	}
	VecLinFree(&t);
    }
}

/* une expression d'indice : somme ?% (entier | $m)? ; 1 si affine */
static int
VecIdxParseExpr(const char *e, Tcl_Size len, VecIdx *ix)
{
    VecIdxParser ip;
    VecLin l;
    int k;

    ip.p = e;
    ip.end = e + len;
    ip.bad = 0;
    memset(ix, 0, sizeof(*ix));
    if (!VipSum(&ip, &l)) {
	return 0;
    }
    VipSkip(&ip);
    if (ip.p < ip.end && *ip.p == '%') {
	VecLin m;

	ip.p++;
	if (!VipFactor(&ip, &m)) {
	    VecLinFree(&l);
	    return 0;
	}
	if (m.nv == 0 && m.c > 0) {
	    ix->mod = 1;
	    ix->modLit = m.c;
	} else if (m.nv == 1 && m.coef[0] == 1 && m.c == 0) {
	    ix->mod = 2;
	    ix->modVar = Tcl_NewStringObj(m.name[0], -1);
	    Tcl_IncrRefCount(ix->modVar);
	} else {
	    VecLinFree(&m);
	    VecLinFree(&l);
	    return 0;
	}
	VecLinFree(&m);
	VipSkip(&ip);
    }
    if (ip.p != ip.end) {
	VecLinFree(&l);
	if (ix->modVar != NULL) {
	    Tcl_DecrRefCount(ix->modVar);
	}
	return 0;
    }
    ix->c = l.c;
    for (k = 0; k < l.nv; k++) {
	ix->var[ix->nv] = Tcl_NewStringObj(l.name[k], -1);
	Tcl_IncrRefCount(ix->var[ix->nv]);
	ix->coef[ix->nv++] = l.coef[k];
    }
    VecLinFree(&l);
    return 1;
}

static void
VecIdxFree(VecIdx *ix)
{
    int k;

    for (k = 0; k < ix->nv; k++) {
	Tcl_DecrRefCount(ix->var[k]);
    }
    if (ix->modVar != NULL) {
	Tcl_DecrRefCount(ix->modVar);
    }
    memset(ix, 0, sizeof(*ix));
}

/*
 * Le texte d'un indice de lindex (un mot) : $v, $v+K, $v-K, [expr {E}],
 * [(E)], un entier. 1 si affine.
 */
static int
VecIdxParse(const char *w, Tcl_Size len, VecIdx *ix)
{
    while (len > 0 && isspace(UCHAR(*w))) {
	w++;
	len--;
    }
    while (len > 0 && isspace(UCHAR(w[len - 1]))) {
	len--;
    }
    if (len >= 2 && w[0] == '[' && w[len - 1] == ']') {
	const char *b = w + 1, *e = w + len - 1;

	while (b < e && isspace(UCHAR(*b))) {
	    b++;
	}
	while (e > b && isspace(UCHAR(e[-1]))) {
	    e--;
	}
	if (e - b >= 2 && *b == '(' && e[-1] == ')') {
	    return VecIdxParseExpr(b, e - b, ix);	/* [(E)] */
	}
	if (e - b > 6 && strncmp(b, "expr", 4) == 0 && isspace(UCHAR(b[4]))) {
	    const char *q = b + 4;

	    while (q < e && isspace(UCHAR(*q))) {
		q++;
	    }
	    if (q < e && *q == '{' && e[-1] == '}') {
		return VecIdxParseExpr(q + 1, e - q - 2, ix);
	    }
	}
	return 0;
    }
    /* un mot nu : ce que lindex accepte (X, X+Y, X-Y ; X et Y : un entier
     * ou $v), que la grammaire d'expr lit pareil */
    {
	Tcl_Size k = 0;
	int terms = 0;

	while (k < len) {
	    if (k > 0 || w[0] == '-') {
		if (k > 0 && w[k] != '+' && w[k] != '-') {
		    return 0;
		}
		if (k > 0 && terms >= 2) {
		    return 0;
		}
		k++;
	    }
	    if (k < len && w[k] == '$') {
		k++;
		if (k >= len || !(isalnum(UCHAR(w[k])) || w[k] == '_')) {
		    return 0;
		}
		while (k < len && (isalnum(UCHAR(w[k])) || w[k] == '_')) {
		    k++;
		}
	    } else if (k < len && isdigit(UCHAR(w[k]))) {
		while (k < len && isdigit(UCHAR(w[k]))) {
		    k++;
		}
	    } else {
		return 0;
	    }
	    terms++;
	}
	if (terms > 2) {
	    return 0;
	}
    }
    return VecIdxParseExpr(w, len, ix);
}

/*
 * [lindex $P IDX ?K?] dans l'expression équivalente : la commande est lindex
 * (la vraie), P une variable simple, IDX un mot, K un entier écrit. Rend la
 * longueur du texte [ … ] reconnu (0 sinon), et ses parties.
 */
static Tcl_Size
VecLindexAt(Tcl_Interp *interp, const char *s, Tcl_Size len, Tcl_Obj **pPtr,
	Tcl_Obj **idxPtr, Tcl_Obj **subPtr)
{
    Tcl_Parse parse;
    const char *src = s + 1, *end = s + len;
    Tcl_Size total = 0;
    Tcl_Token *t;
    Tcl_CmdInfo info;
    int ok = 0, k;

    if (Tcl_ParseCommand(NULL, src, end - src, 1, &parse) != TCL_OK) {
	return 0;
    }
    if (!(parse.term < end && *parse.term == ']' && !parse.incomplete)) {
	Tcl_FreeParse(&parse);
	return 0;		/* une seule commande dans [ ] */
    }
    total = (parse.term + 1) - s;
    if (parse.numWords < 3 || parse.numWords > 4) {
	goto done;
    }
    t = parse.tokenPtr;
    if (t->type != TCL_TOKEN_SIMPLE_WORD || t[1].size != 6
	    || strncmp(t[1].start, "lindex", 6) != 0
	    || !Tcl_GetCommandInfo(interp, "lindex", &info)
	    || info.objProc != Tcl_LindexObjCmd) {
	goto done;
    }
    t += 1 + t->numComponents;
    if (!(t->type == TCL_TOKEN_WORD && t->numComponents == 2
	    && t[1].type == TCL_TOKEN_VARIABLE && t[1].numComponents == 1
	    && VecPlainName(t[2].start, t[2].size))) {
	goto done;
    }
    *pPtr = Tcl_NewStringObj(t[2].start, t[2].size);
    t += 1 + t->numComponents;
    *idxPtr = Tcl_NewStringObj(t->start, t->size);
    if (parse.numWords == 4) {
	t += 1 + t->numComponents;
	if (t->type != TCL_TOKEN_SIMPLE_WORD) {
	    TclDiscard(*pPtr);
	    TclDiscard(*idxPtr);
	    goto done;
	}
	for (k = 0; k < t[1].size; k++) {
	    if (!isdigit(UCHAR(t[1].start[k]))) {
		break;
	    }
	}
	if (k == 0 || k != t[1].size) {
	    TclDiscard(*pPtr);
	    TclDiscard(*idxPtr);
	    goto done;
	}
	*subPtr = Tcl_NewStringObj(t[1].start, t[1].size);
    } else {
	*subPtr = Tcl_NewObj();
    }
    ok = 1;
  done:
    Tcl_FreeParse(&parse);
    return ok ? total : 0;
}

static int
SpValue(Tcl_Interp *interp, Tcl_Token *t, Tcl_DString *out)
{
    const char *s;
    Tcl_Size len;

    if (SpLiteral(t, &s, &len)) {
	Tcl_Obj *o = Tcl_NewStringObj(s, len);
	void *num;
	int type, ok;

	Tcl_IncrRefCount(o);
	ok = Tcl_GetNumberFromObj(NULL, o, &num, &type) == TCL_OK;
	Tcl_DecrRefCount(o);
	if (ok) {
	    Tcl_DStringAppend(out, s, len);
	}
	return ok;
    }
    if (t->type == TCL_TOKEN_WORD && t->numComponents == 2
	    && t[1].type == TCL_TOKEN_VARIABLE && t[1].numComponents == 1) {
	Tcl_DStringAppend(out, t[1].start, t[1].size);	/* $v */
	return 1;
    }
    if (t->type == TCL_TOKEN_WORD && t->numComponents == 3
	    && t[1].type == TCL_TOKEN_VARIABLE && t[1].numComponents == 2
	    && t[3].type == TCL_TOKEN_TEXT) {
	/* v18m : $a(chemin), un chemin écrit (SpPathRewrite le lira) */
	Tcl_DStringAppend(out, t[1].start, t[1].size);
	return 1;
    }
    if (t->type == TCL_TOKEN_WORD && t->numComponents == 1
	    && t[1].type == TCL_TOKEN_COMMAND) {
	/* v18m : [lindex $P IDX ?K?], tel quel (SpPathRewrite le lira) */
	Tcl_Obj *pv = NULL, *iv = NULL, *sv = NULL;

	if (VecLindexAt(interp, t[1].start, t[1].size, &pv, &iv, &sv)
		== t[1].size) {
	    TclDiscard(pv);
	    TclDiscard(iv);
	    TclDiscard(sv);
	    Tcl_DStringAppend(out, t[1].start, t[1].size);
	    return 1;
	}
    }
    if (t->type == TCL_TOKEN_WORD && t->numComponents == 1
	    && t[1].type == TCL_TOKEN_COMMAND) {
	/* [expr {E}] : one command, expr, one braced word */
	Tcl_Parse inner;
	const char *b = t[1].start + 1, *e = t[1].start + t[1].size - 1;
	int ok = 0;

	if (Tcl_ParseCommand(NULL, b, e - b, 0, &inner) != TCL_OK) {
	    return 0;
	}
	if (inner.numWords == 2 && inner.commandStart + inner.commandSize
		>= e - 1) {
	    Tcl_Token *w0 = inner.tokenPtr, *w1 = SpWord(&inner, 1);
	    const char *n;
	    Tcl_Size nl;
	    Tcl_CmdInfo info;
	    Tcl_Obj *nm;

	    if (SpLiteral(w0, &n, &nl) && w1->type == TCL_TOKEN_SIMPLE_WORD
		    && w1[1].start[-1] == '{') {
		nm = Tcl_NewStringObj(n, nl);
		Tcl_IncrRefCount(nm);
		if (Tcl_GetCommandInfo(interp, Tcl_GetString(nm), &info)
			&& info.objProc == Tcl_ExprObjCmd) {
		    Tcl_DStringAppend(out, "(", 1);
		    Tcl_DStringAppend(out, w1[1].start, w1[1].size);
		    Tcl_DStringAppend(out, ")", 1);
		    ok = 1;
		}
		Tcl_DecrRefCount(nm);
	    }
	}
	Tcl_FreeParse(&inner);
	return ok;
    }
    return 0;
}

/* a variable name word: literal and simple */
static int
SpName(Tcl_Token *t, const char **sPtr, Tcl_Size *lenPtr)
{
    Tcl_Size k;

    if (!SpLiteral(t, sPtr, lenPtr) || *lenPtr == 0) {
	return 0;
    }
    for (k = 0; k < *lenPtr; k++) {
	char c = (*sPtr)[k];

	if (c == ':' || c == '(' || c == ')' || c == '{' || c == '}') {
	    return 0;
	}
    }
    return 1;
}

static int
ProfSetCmd(Tcl_Interp *interp, Tcl_Parse *parse, ScriptProf *sp)
{
    const char *n;
    Tcl_Size nl, mark;

    if (parse->numWords == 2) {
	return 1;			/* set v : une lecture, sans effet */
    }
    if (parse->numWords != 3 || !SpName(SpWord(parse, 1), &n, &nl)) {
	SpImpure(sp, "set: a name that is not a simple scalar", NULL, 0);
	return 0;
    }
    SpStatement(sp);
    mark = Tcl_DStringLength(&sp->ex);
    Tcl_DStringAppend(&sp->ex, n, nl);
    Tcl_DStringAppend(&sp->ex, " = ", 3);
    if (!SpValue(interp, SpWord(parse, 2), &sp->ex)) {
	Tcl_DStringSetLength(&sp->ex, mark);
	SpImpure(sp, "set: a value that is not [expr {...}], $v or a number",
		NULL, 0);
	return 0;
    }
    return 1;
}

static int
ProfIncrCmd(Tcl_Interp *interp, Tcl_Parse *parse, ScriptProf *sp)
{
    const char *n;
    Tcl_Size nl, mark;

    if ((parse->numWords != 2 && parse->numWords != 3)
	    || !SpName(SpWord(parse, 1), &n, &nl)) {
	SpImpure(sp, "incr: a name that is not a simple scalar", NULL, 0);
	return 0;
    }
    SpStatement(sp);
    mark = Tcl_DStringLength(&sp->ex);
    Tcl_DStringAppend(&sp->ex, n, nl);
    Tcl_DStringAppend(&sp->ex, " = vecIncr($", 12);
    Tcl_DStringAppend(&sp->ex, n, nl);
    Tcl_DStringAppend(&sp->ex, ", ", 2);
    if (parse->numWords == 2) {
	Tcl_DStringAppend(&sp->ex, "1", 1);
    } else if (!SpValue(interp, SpWord(parse, 2), &sp->ex)) {
	Tcl_DStringSetLength(&sp->ex, mark);
	SpImpure(sp, "incr: an increment that is not [expr {...}], $v or a "
		"number", NULL, 0);
	return 0;
    }
    Tcl_DStringAppend(&sp->ex, ")", 1);
    Tcl_ListObjAppendElement(NULL, sp->integers, Tcl_NewStringObj(n, nl));
    return 1;
}

static int
ProfExprCmd(TCL_UNUSED(Tcl_Interp *), Tcl_Parse *parse, ScriptProf *sp)
{
    Tcl_Token *w = SpWord(parse, 1);

    if (parse->numWords != 2 || w->type != TCL_TOKEN_SIMPLE_WORD
	    || w[1].start[-1] != '{') {
	SpImpure(sp, "expr: an expression that is not one braced word",
		NULL, 0);
	return 0;
    }
    SpStatement(sp);
    Tcl_DStringAppend(&sp->ex, "(", 1);
    Tcl_DStringAppend(&sp->ex, w[1].start, w[1].size);
    Tcl_DStringAppend(&sp->ex, ")", 1);
    return 1;
}

/* a braced script word, translated: (B') ; an empty one: 0 */
static int
SpBody(Tcl_Interp *interp, Tcl_Token *t, ScriptProf *sp)
{
    ScriptProf in;
    int ok;

    if (t->type != TCL_TOKEN_SIMPLE_WORD || t[1].start[-1] != '{') {
	SpImpure(sp, "if: a body that is not one braced word", NULL, 0);
	return 0;
    }
    memset(&in, 0, sizeof(in));
    Tcl_DStringInit(&in.ex);
    in.collects = sp->collects;
    in.integers = sp->integers;
    in.depth = sp->depth + 1;
    ok = ScriptProfileInto(interp, t[1].start, t[1].size, &in);
    if (!ok) {
	SpImpure(sp, in.why, in.whyCmd ? Tcl_GetString(in.whyCmd) : NULL,
		TCL_AUTO_LENGTH);
    } else {
	Tcl_DStringAppend(&sp->ex, "(", 1);
	if (in.n == 0) {
	    Tcl_DStringAppend(&sp->ex, "0", 1);
	} else {
	    Tcl_DStringAppend(&sp->ex, Tcl_DStringValue(&in.ex),
		    Tcl_DStringLength(&in.ex));
	}
	Tcl_DStringAppend(&sp->ex, ")", 1);
    }
    if (in.whyCmd != NULL) {
	Tcl_DecrRefCount(in.whyCmd);
    }
    Tcl_DStringFree(&in.ex);
    return ok;
}

static int
ProfIfCmd(Tcl_Interp *interp, Tcl_Parse *parse, ScriptProf *sp)
{
    int i = 1, closes = 0;
    const char *s;
    Tcl_Size len;

    SpStatement(sp);
    while (1) {
	Tcl_Token *c;

	if (i >= parse->numWords) {
	    goto bad;
	}
	c = SpWord(parse, i++);
	if (c->type != TCL_TOKEN_SIMPLE_WORD || c[1].start[-1] != '{') {
	    SpImpure(sp, "if: a condition that is not one braced word",
		    NULL, 0);
	    return 0;
	}
	Tcl_DStringAppend(&sp->ex, "(", 1);
	Tcl_DStringAppend(&sp->ex, c[1].start, c[1].size);
	Tcl_DStringAppend(&sp->ex, ") ? ", 4);
	if (i < parse->numWords && SpLiteral(SpWord(parse, i), &s, &len)
		&& len == 4 && memcmp(s, "then", 4) == 0) {
	    i++;
	}
	if (i >= parse->numWords) {
	    goto bad;
	}
	if (!SpBody(interp, SpWord(parse, i++), sp)) {
	    return 0;
	}
	Tcl_DStringAppend(&sp->ex, " : ", 3);
	if (i >= parse->numWords) {
	    Tcl_DStringAppend(&sp->ex, "0", 1);
	    break;
	}
	if (!SpLiteral(SpWord(parse, i), &s, &len)) {
	    goto bad;
	}
	if (len == 6 && memcmp(s, "elseif", 6) == 0) {
	    i++;
	    Tcl_DStringAppend(&sp->ex, "(", 1);
	    closes++;
	    continue;
	}
	if (len == 4 && memcmp(s, "else", 4) == 0) {
	    i++;
	}
	if (i != parse->numWords - 1) {
	    goto bad;
	}
	if (!SpBody(interp, SpWord(parse, i), sp)) {
	    return 0;
	}
	break;
    }
    while (closes-- > 0) {
	Tcl_DStringAppend(&sp->ex, ")", 1);
    }
    return 1;
  bad:
    SpImpure(sp, "if: a form not understood", NULL, 0);
    return 0;
}

static int
ProfLappendCmd(Tcl_Interp *interp, Tcl_Parse *parse, ScriptProf *sp)
{
    const char *n;
    Tcl_Size nl;
    int i;

    if (parse->numWords < 2 || !SpName(SpWord(parse, 1), &n, &nl)) {
	SpImpure(sp, "lappend: a name that is not a simple scalar", NULL, 0);
	return 0;
    }
    Tcl_ListObjAppendElement(NULL, sp->collects, Tcl_NewStringObj(n, nl));
    for (i = 2; i < parse->numWords; i++) {
	Tcl_Size mark;

	SpStatement(sp);
	mark = Tcl_DStringLength(&sp->ex);
	if (!SpValue(interp, SpWord(parse, i), &sp->ex)) {
	    Tcl_DStringSetLength(&sp->ex, mark);
	    SpImpure(sp, "lappend: a value that is not [expr {...}], $v or "
		    "a number", NULL, 0);
	    return 0;
	}
    }
    return 1;
}

static int VecPlainName(const char *p, Tcl_Size n);

/*
 * v18m : lassign $a x y … : x = $a(0) ; y = $a(1) … (des chemins par rang,
 * lus comme colonnes par la boucle). Le reste rendu par lassign est perdu :
 * une instruction du corps.
 */
static int
ProfLassignCmd(Tcl_Interp *interp, Tcl_Parse *parse, ScriptProf *sp)
{
    Tcl_Token *w1;
    Tcl_Size k;

    if (parse->numWords < 3) {
	SpImpure(sp, "lassign: no variable", NULL, 0);
	return 0;
    }
    w1 = SpWord(parse, 1);
    if (w1->type == TCL_TOKEN_WORD && w1->numComponents == 1
	    && w1[1].type == TCL_TOKEN_COMMAND) {
	/* v18m : lassign [lindex $P IDX] x y … : x = [lindex $P IDX 0] … */
	Tcl_Obj *pv = NULL, *iv = NULL, *sv = NULL;

	if (VecLindexAt(interp, w1[1].start, w1[1].size, &pv, &iv, &sv)
		!= w1[1].size || sv->length > 0) {
	    if (pv != NULL) {
		TclDiscard(pv);
		TclDiscard(iv);
		TclDiscard(sv);
	    }
	    SpImpure(sp, "lassign: a list that is not $v or [lindex $P i]",
		    NULL, 0);
	    return 0;
	}
	TclDiscard(pv);
	TclDiscard(iv);
	TclDiscard(sv);
	for (k = 2; k < parse->numWords; k++) {
	    const char *n;
	    Tcl_Size nl;
	    char buf[32];

	    if (!SpName(SpWord(parse, k), &n, &nl)) {
		SpImpure(sp, "lassign: a name that is not a simple scalar",
			NULL, 0);
		return 0;
	    }
	    SpStatement(sp);
	    Tcl_DStringAppend(&sp->ex, n, nl);
	    Tcl_DStringAppend(&sp->ex, " = ", 3);
	    Tcl_DStringAppend(&sp->ex, w1[1].start, w1[1].size - 1);
	    snprintf(buf, sizeof(buf), " %" TCL_SIZE_MODIFIER "d]", k - 2);
	    Tcl_DStringAppend(&sp->ex, buf, -1);
	}
	return 1;
    }
    if (!(w1->type == TCL_TOKEN_WORD && w1->numComponents == 2
	    && w1[1].type == TCL_TOKEN_VARIABLE && w1[1].numComponents == 1
	    && VecPlainName(w1[2].start, w1[2].size))) {
	SpImpure(sp, "lassign: a list that is not $v or [lindex $P i]", NULL,
		0);
	return 0;
    }
    for (k = 2; k < parse->numWords; k++) {
	const char *n;
	Tcl_Size nl;

	if (!SpName(SpWord(parse, k), &n, &nl)) {
	    SpImpure(sp, "lassign: a name that is not a simple scalar", NULL,
		    0);
	    return 0;
	}
	SpStatement(sp);
	Tcl_DStringAppend(&sp->ex, n, nl);
	Tcl_DStringAppend(&sp->ex, " = $", 4);
	Tcl_DStringAppend(&sp->ex, w1[2].start, w1[2].size);
	Tcl_DStringAppend(&sp->ex, "(", 1);
	{
	    char buf[32];

	    snprintf(buf, sizeof(buf), "%" TCL_SIZE_MODIFIER "d", k - 2);
	    Tcl_DStringAppend(&sp->ex, buf, -1);
	}
	Tcl_DStringAppend(&sp->ex, ")", 1);
    }
    return 1;
}

static const struct {
    const char *name;		/* (pour le relevé) */
    Tcl_ObjCmdProc *proc;
    CmdProfileProc *profile;
} cmdProfiles[] = {
    {"set", Tcl_SetObjCmd, ProfSetCmd},
    {"incr", Tcl_IncrObjCmd, ProfIncrCmd},
    {"expr", Tcl_ExprObjCmd, ProfExprCmd},
    {"if", Tcl_IfObjCmd, ProfIfCmd},
    {"lappend", Tcl_LappendObjCmd, ProfLappendCmd},
    {"lassign", Tcl_LassignObjCmd, ProfLassignCmd},	/* v18m */
    {NULL, NULL, NULL}
};

static int
ScriptProfileInto(Tcl_Interp *interp, const char *script, Tcl_Size len,
	ScriptProf *sp)
{
    const char *p = script, *end = script + len;
    Tcl_Parse parse;

    if (sp->depth > 32) {
	SpImpure(sp, "too deep", NULL, 0);
	return 0;
    }
    while (p < end) {
	const char *n;
	Tcl_Size nl;
	Tcl_CmdInfo info;
	Tcl_Obj *nm;
	int k, found = -1;

	if (Tcl_ParseCommand(NULL, p, end - p, 0, &parse) != TCL_OK) {
	    SpImpure(sp, "a script that does not parse", NULL, 0);
	    return 0;
	}
	p = parse.commandStart + parse.commandSize;
	if (parse.numWords == 0) {
	    Tcl_FreeParse(&parse);
	    continue;
	}
	if (parse.tokenPtr[0].type == TCL_TOKEN_WORD
		&& parse.tokenPtr[0].numComponents == 1
		&& parse.tokenPtr[1].type == TCL_TOKEN_SUB_EXPR) {
	    /* (E) : une expression de la TIP 759 */
	    SpStatement(sp);
	    Tcl_DStringAppend(&sp->ex, parse.tokenPtr[1].start,
		    parse.tokenPtr[1].size);
	    Tcl_FreeParse(&parse);
	    continue;
	}
	if (!SpLiteral(parse.tokenPtr, &n, &nl)) {
	    SpImpure(sp, "a command name that is computed", NULL, 0);
	    Tcl_FreeParse(&parse);
	    return 0;
	}
	nm = Tcl_NewStringObj(n, nl);
	Tcl_IncrRefCount(nm);
	if (Tcl_GetCommandInfo(interp, Tcl_GetString(nm), &info)) {
	    for (k = 0; cmdProfiles[k].name != NULL; k++) {
		if (info.objProc == cmdProfiles[k].proc) {
		    found = k;
		    break;
		}
	    }
	}
	if (found < 0) {
	    SpImpure(sp, "a command without a profile", n, nl);
	    Tcl_DecrRefCount(nm);
	    Tcl_FreeParse(&parse);
	    return 0;
	}
	if (!cmdProfiles[found].profile(interp, &parse, sp)) {
	    if (sp->whyCmd == NULL) {
		sp->whyCmd = nm;
		Tcl_IncrRefCount(nm);
	    }
	    Tcl_DecrRefCount(nm);
	    Tcl_FreeParse(&parse);
	    return 0;
	}
	Tcl_DecrRefCount(nm);
	Tcl_FreeParse(&parse);
    }
    return 1;
}

/*
 * v18m : les lectures de chemin $a(chemin) de l'expression équivalente
 * deviennent des variables réservées $vecP0, $vecP1… (une par couple
 * variable-chemin) ; paths les associe : {vecP0 {a x} …}. La boucle les lit
 * comme des colonnes de la liste que parcourt a. Un index qui n'est pas un
 * texte simple (une substitution, une parenthèse) reste tel quel : expr le
 * dira impur.
 */
static Tcl_Obj *
SpPathPlaceholder(Tcl_Obj *paths, Tcl_Obj *entry)
{
    Tcl_Obj **pv, *ph;
    Tcl_Size np, m;

    Tcl_ListObjGetElements(NULL, paths, &np, &pv);
    for (m = 0; m + 1 < np; m += 2) {
	if (strcmp(Tcl_GetString(pv[m + 1]), Tcl_GetString(entry)) == 0) {
	    TclDiscard(entry);
	    return pv[m];
	}
    }
    ph = Tcl_ObjPrintf("vecP%" TCL_SIZE_MODIFIER "d", np / 2);
    Tcl_ListObjAppendElement(NULL, paths, ph);
    Tcl_ListObjAppendElement(NULL, paths, entry);
    return ph;
}

static void
SpPathRewrite(Tcl_Interp *interp, const char *s, Tcl_Size len,
	Tcl_DString *out, Tcl_Obj *paths)
{
    Tcl_Size i = 0;

    while (i < len) {
	char c = s[i];

	if (c == '[') {
	    /* v18m, étape 3 : [lindex $P IDX ?K?] : {P IDX K} */
	    Tcl_Obj *pv = NULL, *iv = NULL, *sv = NULL, *three[3], *ph;
	    Tcl_Size n = VecLindexAt(interp, s + i, len - i, &pv, &iv, &sv);

	    if (n > 0) {
		three[0] = pv;
		three[1] = iv;
		three[2] = sv;
		ph = SpPathPlaceholder(paths, Tcl_NewListObj(3, three));
		Tcl_DStringAppend(out, "$", 1);
		Tcl_DStringAppend(out, Tcl_GetString(ph), -1);
		i += n;
		continue;
	    }
	}

	if (c == '"') {
	    Tcl_Size j = i + 1;

	    while (j < len && s[j] != '"') {
		j += (s[j] == '\\' && j + 1 < len) ? 2 : 1;
	    }
	    j = (j < len) ? j + 1 : len;
	    Tcl_DStringAppend(out, s + i, j - i);
	    i = j;
	    continue;
	}
	if (c == '{') {
	    Tcl_Size j = i + 1;
	    int lvl = 1;

	    while (j < len && lvl > 0) {
		lvl += (s[j] == '{') - (s[j] == '}');
		j++;
	    }
	    Tcl_DStringAppend(out, s + i, j - i);
	    i = j;
	    continue;
	}
	if (c == '$' && i + 1 < len && (isalnum(UCHAR(s[i + 1]))
		|| s[i + 1] == '_')) {
	    Tcl_Size j = i + 1, q;

	    while (j < len && (isalnum(UCHAR(s[j])) || s[j] == '_')) {
		j++;
	    }
	    if (j < len && s[j] == '(') {
		for (q = j + 1; q < len && s[q] != ')'
			&& strchr("$[\\( \t\n\"{}", s[q]) == NULL; q++) {
		}
		if (q < len && s[q] == ')' && q > j + 1) {
		    Tcl_Obj **pv, *pair, *ph = NULL;
		    Tcl_Size np, m;

		    Tcl_ListObjGetElements(NULL, paths, &np, &pv);
		    for (m = 0; m + 1 < np; m += 2) {
			Tcl_Obj *vn, *ix;

			Tcl_ListObjIndex(NULL, pv[m + 1], 0, &vn);
			Tcl_ListObjIndex(NULL, pv[m + 1], 1, &ix);
			if ((Tcl_Size) strlen(Tcl_GetString(vn)) == j - i - 1
				&& memcmp(Tcl_GetString(vn), s + i + 1,
				j - i - 1) == 0
				&& (Tcl_Size) strlen(Tcl_GetString(ix)) == q - j - 1
				&& memcmp(Tcl_GetString(ix), s + j + 1,
				q - j - 1) == 0) {
			    ph = pv[m];
			    break;
			}
		    }
		    if (ph == NULL) {
			Tcl_Obj *two[2];

			ph = Tcl_ObjPrintf("vecP%" TCL_SIZE_MODIFIER "d", np / 2);
			two[0] = Tcl_NewStringObj(s + i + 1, j - i - 1);
			two[1] = Tcl_NewStringObj(s + j + 1, q - j - 1);
			pair = Tcl_NewListObj(2, two);
			Tcl_ListObjAppendElement(NULL, paths, ph);
			Tcl_ListObjAppendElement(NULL, paths, pair);
		    }
		    Tcl_DStringAppend(out, "$", 1);
		    Tcl_DStringAppend(out, Tcl_GetString(ph), -1);
		    i = q + 1;
		    continue;
		}
	    }
	    Tcl_DStringAppend(out, s + i, j - i);
	    i = j;
	    continue;
	}
	Tcl_DStringAppend(out, s + i, 1);
	i++;
    }
}

/*
 * The profile of a script: the profile of its equivalent expression
 * (TclExprProfile), with "expr" (that expression), "collects" (lists
 * filled by lappend, which must not be read as numbers) and "integers"
 * (incr variables). Impure: "why" and "command".
 */
int
TclScriptProfile(Tcl_Interp *interp, const char *script, Tcl_Size len,
	Tcl_Obj **profilePtr)
{
    ScriptProf sp;
    Tcl_Obj *d = NULL;
    int ok;

    memset(&sp, 0, sizeof(sp));
    Tcl_DStringInit(&sp.ex);
    sp.collects = Tcl_NewListObj(0, NULL);
    sp.integers = Tcl_NewListObj(0, NULL);
    sp.paths = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(sp.collects);
    Tcl_IncrRefCount(sp.integers);
    Tcl_IncrRefCount(sp.paths);
    ok = ScriptProfileInto(interp, script, len, &sp);
    if (ok) {
	/* vecIncr est la traduction d'incr : écrit par l'utilisateur, ce
	 * serait une fonction inconnue pour expr */
	Tcl_Size k;

	for (k = 0; k + 7 <= len; k++) {
	    if (memcmp(script + k, "vecIncr", 7) == 0) {
		ok = 0;
		SpImpure(&sp, "the reserved name vecIncr", NULL, 0);
		break;
	    }
	}
    }
    if (ok) {
	/* v18m : vecP0, vecP1… nomment les lectures de chemin */
	Tcl_Size k;

	for (k = 0; k + 5 <= len; k++) {
	    if (memcmp(script + k, "vecP", 4) == 0
		    && isdigit(UCHAR(script[k + 4]))) {
		ok = 0;
		SpImpure(&sp, "the reserved name vecP<n>", NULL, 0);
		break;
	    }
	}
    }
    if (ok && sp.n > 0) {
	Tcl_DString rw;

	Tcl_DStringInit(&rw);
	SpPathRewrite(interp, Tcl_DStringValue(&sp.ex),
		Tcl_DStringLength(&sp.ex), &rw, sp.paths);
	Tcl_DStringSetLength(&sp.ex, 0);
	Tcl_DStringAppend(&sp.ex, Tcl_DStringValue(&rw),
		Tcl_DStringLength(&rw));
	Tcl_DStringFree(&rw);
    }
    if (ok && sp.n > 0) {
	if (TclExprProfile(interp, Tcl_DStringValue(&sp.ex),
		Tcl_DStringLength(&sp.ex), &d) != TCL_OK) {
	    /* (une expression qui ne s'analyse pas : la boucle le dira) */
	    Tcl_ResetResult(interp);
	    d = NULL;
	    ok = 0;
	    SpImpure(&sp, "an expression that does not parse", NULL, 0);
	}
    }
    if (d == NULL) {
	d = Tcl_NewDictObj();
	TclDictPut(NULL, d, "pure", Tcl_NewBooleanObj(ok));
	TclDictPut(NULL, d, "why", Tcl_NewStringObj(sp.why ? sp.why : "",
		-1));
    } else {
	/* lappend L : L ne doit être ni lue ni écrite comme un nombre */
	Tcl_Obj **cv, *w, *r;
	Tcl_Size nc, k;

	Tcl_Obj *kw = Tcl_NewStringObj("writes", -1);
	Tcl_Obj *kr = Tcl_NewStringObj("reads", -1);
	Tcl_Obj *km = Tcl_NewStringObj("mapexpr", -1);

	Tcl_IncrRefCount(kw);
	Tcl_IncrRefCount(kr);
	Tcl_IncrRefCount(km);
	Tcl_DictObjGet(NULL, d, kw, &w);
	Tcl_DictObjGet(NULL, d, kr, &r);
	Tcl_ListObjGetElements(NULL, sp.collects, &nc, &cv);
	for (k = 0; k < nc; k++) {
	    Tcl_Obj *both[2] = {w, r};
	    int j;

	    for (j = 0; j < 2; j++) {
		Tcl_Obj **ev;
		Tcl_Size ne, m;

		if (both[j] == NULL) {
		    continue;
		}
		Tcl_ListObjGetElements(NULL, both[j], &ne, &ev);
		for (m = 0; m < ne; m++) {
		    if (strcmp(Tcl_GetString(ev[m]),
			    Tcl_GetString(cv[k])) == 0) {
			SpImpure(&sp, "a collected list also used as a number",
				NULL, 0);
		    }
		}
	    }
	}
	{
	    /* v18m, étape 3 : chaque [lindex $P IDX] : IDX affine ; ni P ni
	     * une variable de l'indice écrite par le corps */
	    Tcl_Obj **pv;
	    Tcl_Size np, m;

	    Tcl_ListObjGetElements(NULL, sp.paths, &np, &pv);
	    for (m = 1; m < np; m += 2) {
		Tcl_Obj **ev;
		Tcl_Size ne;
		VecIdx ix;
		Tcl_Size il;
		const char *it;
		int q;

		if (Tcl_ListObjGetElements(NULL, pv[m], &ne, &ev) != TCL_OK
			|| ne != 3) {
		    continue;
		}
		it = Tcl_GetStringFromObj(ev[1], &il);
		if (!VecIdxParse(it, il, &ix)) {
		    SpImpure(&sp, "an index that is not affine (a·i + b, "
			    "?% m?)", NULL, 0);
		    continue;
		}
		if (VecListHas(w, ev[0])) {
		    SpImpure(&sp, "a list read by index and written in the "
			    "body", NULL, 0);
		}
		for (q = 0; q < ix.nv; q++) {
		    if (VecListHas(w, ix.var[q])) {
			SpImpure(&sp, "an index variable written in the body",
				NULL, 0);
		    }
		}
		if (ix.modVar != NULL && VecListHas(w, ix.modVar)) {
		    SpImpure(&sp, "an index variable written in the body",
			    NULL, 0);
		}
		VecIdxFree(&ix);
	    }
	}
	if (sp.why != NULL) {
	    TclDictPut(NULL, d, "pure", Tcl_NewBooleanObj(0));
	    TclDictPut(NULL, d, "why", Tcl_NewStringObj(sp.why, -1));
	}
	Tcl_DictObjRemove(NULL, d, km);
	Tcl_DecrRefCount(kw);
	Tcl_DecrRefCount(kr);
	Tcl_DecrRefCount(km);
    }
    TclDictPut(NULL, d, "command", sp.whyCmd ? sp.whyCmd : Tcl_NewObj());
    TclDictPut(NULL, d, "expr", Tcl_NewStringObj(Tcl_DStringValue(&sp.ex),
	    Tcl_DStringLength(&sp.ex)));
    TclDictPut(NULL, d, "collects", sp.collects);
    TclDictPut(NULL, d, "integers", sp.integers);
    TclDictPut(NULL, d, "paths", sp.paths);
    if (sp.whyCmd != NULL) {
	Tcl_DecrRefCount(sp.whyCmd);
    }
    Tcl_DecrRefCount(sp.collects);
    Tcl_DecrRefCount(sp.integers);
    Tcl_DecrRefCount(sp.paths);
    Tcl_DStringFree(&sp.ex);
    *profilePtr = d;
    return TCL_OK;
}

/*
 * v18l, étape 3 : un foreach dont le corps est pur au sens du profil des
 * commandes (TclScriptProfile) s'exécute en nombres bruts, élément par
 * élément : l'expression équivalente est lue par l'analyseur de type map
 * avec affectations et séquences (MSeq), et évaluée par TclTypeMEval sur un
 * tableau de variables à nous. Aucune variable Tcl n'est touchée avant la
 * fin ; à la fin, chaque variable écrite reçoit sa dernière valeur par
 * Tcl_ObjSetVar2 (donc par son contrat), et chaque variable de boucle son
 * dernier élément tel quel. Dès qu'une garde échoue (un élément qui n'est
 * pas un nombre, un débordement, une division par zéro, un incr devenu
 * double, une écriture finale refusée), rien n'a changé (ou tout est remis)
 * et la boucle ordinaire reprend depuis le début : elle donne le résultat
 * ou l'erreur à sa place.
 */

static int VecNumericContract(Tcl_Interp *interp, Tcl_Obj *name);
#define VEC_MIN 16		/* en dessous : la boucle ordinaire */
#define VEC_MIN_INDEX 4		/* v18m : lecture par indice, liste typée */
#define VEC_MIN_OBJ 10		/* v18m : liste non typée, champs d'objets */

/* la chaîne de o est-elle l'écriture canonique de son nombre (celle
 * qu'aurait un résultat d'expr) ? sans chaîne : oui */
int
TclTypeMCanonText(Tcl_Obj *o)
{
    MNum v;
    char buf[TCL_DOUBLE_SPACE + 2];

    if (TclIsAnnotated(o)) {
	return 0;			/* (v18n : une valeur typée rendue telle
					 * quelle garde son type, qu'un résultat
					 * n'a pas) */
    }
    o = TCL_ANNOT_CONTENT(o);
    if (o->bytes == NULL) {
	return 1;
    }
    if (!TclTypeMNumOf(o, &v)) {
	return 0;
    }
    if (v.isD) {
	Tcl_PrintDouble(NULL, v.d, buf);
    } else {
	snprintf(buf, sizeof(buf), "%" TCL_LL_MODIFIER "d", (long long) v.w);
    }
    return strcmp(buf, o->bytes) == 0;
}

/* toute affectation rend-elle une valeur neuve ? (v = $w garde la chaîne
 * de w, v = 0x10 son écriture : la boucle ordinaire) */
static int
MAllAssignFresh(const MProg *g)
{
    int i;

    for (i = 0; i < g->nn; i++) {
	if (g->n[i].kind == MN_ASSIGN && !TclTypeMFresh(g, g->n[i].a)) {
	    return 0;
	}
    }
    return 1;
}

static int
VecListHas(Tcl_Obj *list, Tcl_Obj *name)
{
    Tcl_Obj **ev;
    Tcl_Size n, k;

    if (list == NULL
	    || Tcl_ListObjGetElements(NULL, list, &n, &ev) != TCL_OK) {
	return 0;
    }
    for (k = 0; k < n; k++) {
	if (strcmp(Tcl_GetString(ev[k]), Tcl_GetString(name)) == 0) {
	    return 1;
	}
    }
    return 0;
}

static Tcl_Obj *
VecDictList(Tcl_Obj *d, const char *key)
{
    Tcl_Obj *k = Tcl_NewStringObj(key, -1), *v = NULL;

    Tcl_IncrRefCount(k);
    Tcl_DictObjGet(NULL, d, k, &v);
    Tcl_DecrRefCount(k);
    return v;
}

/* v18m : la longueur d'une liste du profil (et non celle de son texte :
 * une liste sans texte a ->length 0 ; c'est ainsi qu'un lappend passait
 * pour une absence de collecte) */
static Tcl_Size
VecListLen(Tcl_Obj *l)
{
    Tcl_Size n = 0;

    if (l == NULL || Tcl_ListObjLength(NULL, l, &n) != TCL_OK) {
	return 1;		/* (illisible : pas vide) */
    }
    return n;
}

/*
 * v18l : le corps analysé une fois. Le cache de l'interpréteur garde, par
 * espace de noms et par texte de corps, le programme lu (MProg), ses
 * variables classées, ou la raison du refus ; il est valable tant que
 * l'époque de compilation n'a pas bougé (une commande redéfinie la fait
 * avancer). Au plus VEC_CACHE corps ; au-delà, le cache est vidé.
 */
#define VEC_CACHE 512

static void
VecScriptEntryFree(VecScriptEntry *ce)
{
    TclTypeMProgFree(&ce->g);
    TclTypeMLFree(&ce->ml);
    if (ce->dx.ops != NULL) {
	Tcl_Free(ce->dx.ops);
    }
    if (ce->hp != NULL) {
	int h;

	for (h = 0; h < ce->nh; h++) {
	    if (ce->hp[h].ops != NULL) {
		Tcl_Free(ce->hp[h].ops);
	    }
	}
	Tcl_Free(ce->hp);
    }
    if (ce->dres.ops != NULL) {
	Tcl_Free(ce->dres.ops);
    }
    if (ce->pvar != NULL) {
	Tcl_Free(ce->pvar);
	Tcl_Free(ce->pix);
	Tcl_Free(ce->psub);
    }
    if (ce->colOf != NULL) {
	Tcl_Free(ce->colOf);
    }
    if (ce->pidx != NULL) {
	Tcl_Size k, np = 0;

	Tcl_ListObjLength(NULL, ce->paths, &np);
	for (k = 0; k < np / 2; k++) {
	    if (ce->pidx[k].nv >= 0) {
		VecIdxFree(&ce->pidx[k]);
	    }
	}
	Tcl_Free(ce->pidx);
    }
    if (ce->paths != NULL) {
	Tcl_DecrRefCount(ce->paths);
    }
    if (ce->written != NULL) {
	Tcl_Free(ce->written);
	Tcl_Free(ce->temp);
	Tcl_Free(ce->isInt);
    }
    Tcl_Free(ce);
}

/*
 * v18m : le cache a deux niveaux. La table par texte (espace de noms +
 * corps) garde les entrées ; devant elle, 64 cases rangées par l'adresse du
 * Tcl_Obj du corps évitent de refaire la clé et de la hacher à chaque
 * appel. Une case est vérifiée (même objet, même espace de noms, même
 * époque, même texte : memcmp, pour qu'un objet libéré puis réutilisé ne
 * passe jamais pour un autre) ; elle garde aussi le verdict de VecBodyForm
 * (la forme de type map), pour foreach et pour lmap. Vider la table vide
 * les cases.
 */
#define VEC_SLOTS 64

typedef struct VecCache {
    Tcl_HashTable text;
    VecSlot slot[VEC_SLOTS];
    const char *last;		/* v18n : la dernière voie qui a fait une
				 * boucle (::tcl::unsupported::veclast) */
} VecCache;

static void
VecSlotReset(VecSlot *sl)
{
    int k;

    if (sl->text != NULL) {
	Tcl_Free(sl->text);
    }
    for (k = 0; k < 2; k++) {
	if (sl->fex[k] != NULL) {
	    Tcl_DecrRefCount(sl->fex[k]);
	}
	if (sl->ffv[k] != NULL) {
	    Tcl_DecrRefCount(sl->ffv[k]);
	}
    }
    for (k = 0; k < 4; k++) {
	if (sl->vdup[k] != NULL) {
	    Tcl_DecrRefCount(sl->vdup[k]);
	}
    }
    VecNestFreeAny(sl->nest);
    TclTypeVecPCallFree(sl->pcall);
    TclTypeVecGraphFreeAny(sl->graph);
    memset(sl, 0, sizeof(*sl));
}

static void
VecScriptCacheClear(VecCache *c)
{
    Tcl_HashSearch hs;
    Tcl_HashEntry *h;
    int k;

    for (k = 0; k < VEC_SLOTS; k++) {
	VecSlotReset(&c->slot[k]);
    }
    for (h = Tcl_FirstHashEntry(&c->text, &hs); h != NULL;
	    h = Tcl_NextHashEntry(&hs)) {
	VecScriptEntryFree((VecScriptEntry *) Tcl_GetHashValue(h));
    }
    Tcl_DeleteHashTable(&c->text);
    Tcl_InitHashTable(&c->text, TCL_STRING_KEYS);
}

static void
VecScriptCacheDelete(void *cd, TCL_UNUSED(Tcl_Interp *))
{
    VecCache *c = (VecCache *) cd;

    VecScriptCacheClear(c);
    Tcl_DeleteHashTable(&c->text);
    Tcl_Free(c);
}

static VecCache *
VecCacheOf(Tcl_Interp *interp)
{
    VecCache *c = (VecCache *) Tcl_GetAssocData(interp, "tclVecScript",
	    NULL);

    if (c == NULL) {
	c = (VecCache *) Tcl_Alloc(sizeof(VecCache));
	memset(c, 0, sizeof(VecCache));
	Tcl_InitHashTable(&c->text, TCL_STRING_KEYS);
	Tcl_SetAssocData(interp, "tclVecScript", VecScriptCacheDelete, c);
    }
    return c;
}

static void
VecLastSet(Tcl_Interp *interp, const char *name)
{
    VecCacheOf(interp)->last = name;
}

static const char *
VecLastTake(Tcl_Interp *interp)
{
    VecCache *c = VecCacheOf(interp);
    const char *r = c->last;

    c->last = NULL;
    return r;
}

/* la case du corps, vérifiée ; remise à neuf si elle était à un autre */
VecSlot *
TclTypeVecSlotOf(Tcl_Interp *interp, Tcl_Obj *bodyObj)
{
    VecCache *c = VecCacheOf(interp);
    VecSlot *sl = &c->slot[((uintptr_t) bodyObj >> 4) % VEC_SLOTS];
    Tcl_Namespace *ns = Tcl_GetCurrentNamespace(interp);
    Tcl_Size epoch = ((Interp *) interp)->compileEpoch, len;
    const char *body = Tcl_GetStringFromObj(bodyObj, &len);

    if (sl->obj == bodyObj && sl->ns == ns && sl->epoch == epoch
	    && sl->len == len && memcmp(sl->text, body, (size_t) len) == 0) {
	return sl;
    }
    VecSlotReset(sl);
    sl->obj = bodyObj;
    sl->ns = ns;
    sl->epoch = epoch;
    sl->len = len;
    sl->text = (char *) Tcl_Alloc((size_t) len + 1);
    memcpy(sl->text, body, (size_t) len + 1);
    return sl;
}

static VecScriptEntry *
VecScriptGet(Tcl_Interp *interp, Tcl_Obj *bodyObj)
{
    VecCache *c = VecCacheOf(interp);
    Tcl_HashTable *t = &c->text;
    VecSlot *sl = TclTypeVecSlotOf(interp, bodyObj);
    Tcl_Namespace *ns = Tcl_GetCurrentNamespace(interp);
    Tcl_Size epoch = ((Interp *) interp)->compileEpoch, blen;
    Tcl_DString key;
    Tcl_HashEntry *h;
    VecScriptEntry *ce;
    const char *body;
    Tcl_Obj *prof = NULL, *writes, *temps, *ints, *collects, *exo, *pure;
    int isNew, b = 0, i;

    if (sl->ce != NULL) {
	return sl->ce;		/* v18m : la case suffit */
    }
    body = Tcl_GetStringFromObj(bodyObj, &blen);
    Tcl_DStringInit(&key);
    Tcl_DStringAppend(&key, ns->fullName, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&key, "\n", 1);
    Tcl_DStringAppend(&key, body, blen);
    h = Tcl_FindHashEntry(t, Tcl_DStringValue(&key));
    if (h != NULL) {
	ce = (VecScriptEntry *) Tcl_GetHashValue(h);
	if (ce->epoch == epoch) {
	    Tcl_DStringFree(&key);
	    sl->ce = ce;
	    return ce;
	}
	/* (une autre époque : aucune case valide ne la désigne) */
	VecScriptEntryFree(ce);
	Tcl_DeleteHashEntry(h);
    }
    if (t->numEntries >= VEC_CACHE) {
	VecScriptCacheClear(c);
	sl = TclTypeVecSlotOf(interp, bodyObj);	/* (la case a été vidée) */
    }
    ce = (VecScriptEntry *) Tcl_Alloc(sizeof(VecScriptEntry));
    memset(ce, 0, sizeof(VecScriptEntry));
    ce->epoch = epoch;
    h = Tcl_CreateHashEntry(t, Tcl_DStringValue(&key), &isNew);
    Tcl_SetHashValue(h, ce);
    Tcl_DStringFree(&key);
    sl->ce = ce;

    TclScriptProfile(interp, body, blen, &prof);
    Tcl_IncrRefCount(prof);
    pure = VecDictList(prof, "pure");
    if (pure == NULL || Tcl_GetBooleanFromObj(NULL, pure, &b) != TCL_OK
	    || !b) {
	ce->why = "the body is not pure (scriptprofile)";
	goto done;
    }
    writes = VecDictList(prof, "writes");
    temps = VecDictList(prof, "temps");
    ints = VecDictList(prof, "integers");
    collects = VecDictList(prof, "collects");
    exo = VecDictList(prof, "expr");
    if (collects != NULL && VecListLen(collects) > 0) {
	ce->why = "a list collected by lappend (not yet vectorized)";
	goto done;
    }
    if (exo == NULL || *Tcl_GetString(exo) == '\0') {
	ce->why = "an empty body";
	goto done;
    }
    {
	Tcl_Obj *pa = VecDictList(prof, "paths");
	Tcl_Size np;

	if (pa != NULL && Tcl_ListObjLength(NULL, pa, &np) == TCL_OK
		&& np > 0) {
	    Tcl_Size q;

	    ce->paths = Tcl_DuplicateObj(pa);
	    Tcl_IncrRefCount(ce->paths);
	    ce->pidx = (VecIdx *) Tcl_Alloc(sizeof(VecIdx) * (size_t) (np / 2));
	    for (q = 0; q < np / 2; q++) {
		Tcl_Obj *ent, *it;
		Tcl_Size ne, il;
		const char *itx;

		memset(&ce->pidx[q], 0, sizeof(VecIdx));
		ce->pidx[q].nv = -1;
		Tcl_ListObjIndex(NULL, ce->paths, 2 * q + 1, &ent);
		Tcl_ListObjLength(NULL, ent, &ne);
		if (ne == 3) {
		    Tcl_ListObjIndex(NULL, ent, 1, &it);
		    itx = Tcl_GetStringFromObj(it, &il);
		    if (!VecIdxParse(itx, il, &ce->pidx[q])) {
			ce->pidx[q].nv = -1;
			ce->why = "an index that is not affine";
			goto done;
		    }
		}
	    }
	}
    }
    /* l'expression équivalente, lue avec affectations et séquences */
    ce->root = TclTypeMParse(&ce->g, Tcl_GetString(exo), 1);
    if (ce->g.bad || ce->root < 0) {
	ce->why = "the equivalent expression is outside the vectorizable subset";
	goto done;
    }
    /* une affectation qui peut garder un opérande tel quel (v = $w,
     * max, ?:) : la chaîne d'un nombre lu doit alors être son écriture
     * canonique, sinon la boucle ordinaire (qui garderait "03", "1.50") */
    ce->asIs = !MAllAssignFresh(&ce->g);
    /* v18m : le corps traduit une fois en programme linéaire (et en
     * programme flottant quand tout s'y calcule en flottants) */
    TclTypeMLCompile(&ce->g, ce->root, &ce->ml);
    ce->mlOK = !ce->ml.bad && ce->ml.maxDepth <= 64;
    if (TclTypeMDType(&ce->g, ce->root) == 1) {
	TclTypeMDCompile(&ce->g, ce->root, &ce->dx);
	ce->dxOK = ce->dx.maxDepth <= 32;
    }
    ce->written = (int *) Tcl_Alloc(sizeof(int) * (size_t) (ce->g.nnames + 1));
    ce->temp = (int *) Tcl_Alloc(sizeof(int) * (size_t) (ce->g.nnames + 1));
    ce->isInt = (int *) Tcl_Alloc(sizeof(int) * (size_t) (ce->g.nnames + 1));
    for (i = 0; i < ce->g.nnames; i++) {
	ce->written[i] = VecListHas(writes, ce->g.names[i]);
	ce->temp[i] = VecListHas(temps, ce->g.names[i]);
	ce->isInt[i] = VecListHas(ints, ce->g.names[i]);
    }
    /* v18m : les sous-calculs par blocs, et le résidu */
    ce->accW = -1;
    if (ce->dxOK) {
	int *hmap = (int *) Tcl_Alloc(sizeof(int) * (size_t) (ce->g.nn + 1));
	int nh = 0, j, ok = 1;

	for (j = 0; j < ce->g.nn; j++) {
	    hmap[j] = -1;
	}
	TclTypeMHoistFind(&ce->g, ce->root, ce->written, hmap, &nh, 16);
	if (nh > 0) {
	    ce->hp = (MDProg *) Tcl_Alloc(sizeof(MDProg) * (size_t) nh);
	    memset(ce->hp, 0, sizeof(MDProg) * (size_t) nh);
	    ce->nh = nh;
	    for (j = 0; j < ce->g.nn; j++) {
		if (hmap[j] >= 0) {
		    MDProg *hp = &ce->hp[hmap[j]];

		    TclTypeMDCompile(&ce->g, j, hp);
		    if (hp->maxDepth > 32) {
			ok = 0;
		    }
		    if (hp->maxDepth > ce->hDepth) {
			ce->hDepth = hp->maxDepth;
		    }
		}
	    }
	    TclTypeMDCompileH(&ce->g, ce->root, &ce->dres, hmap, ce->g.nnames);
	    if (ce->dres.maxDepth > 32) {
		ok = 0;
	    }
	    if (ok && ce->dres.nops == 4 && ce->dres.ops[3].op == MD_STORE
		    && ce->dres.ops[0].op == MD_VAR
		    && ce->dres.ops[1].op == MD_VAR) {
		const MDOp *o = ce->dres.ops;
		int w = o[3].arg, op = o[2].op, nn = ce->g.nnames;

		if (o[0].arg == w && o[1].arg >= nn && (op == MD_ADD
			|| op == MD_SUB || op == MD_MUL)) {
		    ce->accW = w;		/* s = s op T */
		    ce->accH = o[1].arg - nn;
		    ce->accOp = op;
		} else if (o[1].arg == w && o[0].arg >= nn
			&& (op == MD_ADD || op == MD_MUL)) {
		    ce->accW = w;		/* s = T op s (commutatif) */
		    ce->accH = o[0].arg - nn;
		    ce->accOp = op;
		}
	    }
	    if (!ok) {
		for (j = 0; j < nh; j++) {
		    if (ce->hp[j].ops != NULL) {
			Tcl_Free(ce->hp[j].ops);
		    }
		}
		Tcl_Free(ce->hp);
		ce->hp = NULL;
		ce->nh = 0;
		ce->accW = -1;
		if (ce->dres.ops != NULL) {
		    Tcl_Free(ce->dres.ops);
		}
		memset(&ce->dres, 0, sizeof(MDProg));
	    }
	}
	Tcl_Free(hmap);
    }
    /* v18m : les chemins défaits une fois (les objets restent tenus par
     * ce->paths), et pour chaque variable du corps son chemin */
    ce->colOf = (int *) Tcl_Alloc(sizeof(int) * (size_t) (ce->g.nnames + 1));
    for (i = 0; i < ce->g.nnames; i++) {
	ce->colOf[i] = -1;
    }
    if (ce->paths != NULL) {
	Tcl_Size q, np;

	Tcl_ListObjLength(NULL, ce->paths, &np);
	ce->npaths = np / 2;
	ce->pvar = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
		* (size_t) (ce->npaths + 1));
	ce->pix = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
		* (size_t) (ce->npaths + 1));
	ce->psub = (Tcl_WideInt *) Tcl_Alloc(sizeof(Tcl_WideInt)
		* (size_t) (ce->npaths + 1));
	for (q = 0; q < ce->npaths; q++) {
	    Tcl_Obj *ph, *pair, *sb = NULL;
	    Tcl_Size ne;

	    Tcl_ListObjIndex(NULL, ce->paths, 2 * q, &ph);
	    Tcl_ListObjIndex(NULL, ce->paths, 2 * q + 1, &pair);
	    Tcl_ListObjIndex(NULL, pair, 0, &ce->pvar[q]);
	    Tcl_ListObjIndex(NULL, pair, 1, &ce->pix[q]);
	    ce->psub[q] = -1;
	    Tcl_ListObjLength(NULL, pair, &ne);
	    if (ne == 3) {
		Tcl_ListObjIndex(NULL, pair, 2, &sb);
		if (sb != NULL && Tcl_GetString(sb)[0] != '\0') {
		    Tcl_GetWideIntFromObj(NULL, sb, &ce->psub[q]);
		}
	    }
	    for (i = 0; i < ce->g.nnames; i++) {
		if (strcmp(Tcl_GetString(ce->g.names[i]), Tcl_GetString(ph))
			== 0) {
		    ce->colOf[i] = (int) q;
		}
	    }
	}
    }
  done:
    Tcl_DecrRefCount(prof);
    return ce;
}

/*
 * v18m : la colonne $L(*.chemin) en nombres bruts, pour une lecture de
 * chemin $a(chemin) dans un corps (a parcourt L). Sur des objets, un champ
 * (ou un rang) de produit se lit en un passage, sans colonne d'objets ; sur
 * des cases, la colonne (une vue) se lit à son pas ; sinon, la lecture du
 * chemin, puis ses éléments. asIs : les nombres lus doivent être écrits sous
 * leur forme canonique (les cases n'ont pas d'écriture). NULL et *whyPtr :
 * la boucle ordinaire.
 */
/* une case scalaire (genre 0 signé, 1 non signé, 2 flottant) en nombre */
int
TclTypeVecCellNum(const unsigned char *q, int ckind, int csize, MNum *out)
{
    if (ckind == 2) {
	out->isD = 1;
	if (csize == 8) {
	    memcpy(&out->d, q, 8);
	} else {
	    float fl;

	    memcpy(&fl, q, 4);
	    out->d = fl;
	}
	return 1;
    }
    out->isD = 0;
    switch (csize) {
    case 1:
	out->w = (ckind == 0) ? (Tcl_WideInt) *(const signed char *) q
		: (Tcl_WideInt) *q;
	return 1;
    case 2: {
	uint16_t u;

	memcpy(&u, q, 2);
	out->w = (ckind == 0) ? (Tcl_WideInt) (int16_t) u : u;
	return 1;
    }
    case 4: {
	uint32_t u;

	memcpy(&u, q, 4);
	out->w = (ckind == 0) ? (Tcl_WideInt) (int32_t) u : u;
	return 1;
    }
    default: {
	uint64_t u;

	memcpy(&u, q, 8);
	if (ckind == 1 && u > (uint64_t) INT64_MAX) {
	    return 0;
	}
	out->w = (Tcl_WideInt) u;
	return 1;
    }
    }
}

/*
 * v18m, étape 3 : les entiers d'une liste de boucle (n). Un lseq (une
 * série arithmétique) se lit par son début et son pas, sans un objet par
 * élément ; sinon, chaque élément doit être un entier.
 */
static int
VecIntSeq(Tcl_Obj *list, Tcl_Size n, Tcl_WideInt *out)
{
    Tcl_Obj *c = TCL_ANNOT_CONTENT(list), **ev;
    Tcl_Size k, ne;
    MNum v;

    if (c->typePtr != NULL && strcmp(c->typePtr->name, "arithseries") == 0
	    && n >= 1) {
	Tcl_Obj *a = NULL, *b = NULL;
	MNum va, vb;
	Tcl_WideInt step = 0;
	int ok;

	Tcl_ListObjIndex(NULL, c, 0, &a);
	if (a != NULL) {
	    Tcl_IncrRefCount(a);
	}
	if (n >= 2) {
	    Tcl_ListObjIndex(NULL, c, 1, &b);
	    if (b != NULL) {
		Tcl_IncrRefCount(b);
	    }
	}
	ok = a != NULL && TclTypeMNumOf(a, &va) && !va.isD
		&& (n < 2 || (b != NULL && TclTypeMNumOf(b, &vb) && !vb.isD
		&& !__builtin_sub_overflow(vb.w, va.w, &step)));
	if (a != NULL) {
	    Tcl_DecrRefCount(a);
	}
	if (b != NULL) {
	    Tcl_DecrRefCount(b);
	}
	if (ok) {
	    Tcl_WideInt x = va.w;

	    for (k = 0; k < n; k++) {
		out[k] = x;
		if (k + 1 < n && __builtin_add_overflow(x, step, &x)) {
		    return 0;
		}
	    }
	    return 1;
	}
    }
    if (Tcl_ListObjGetElements(NULL, c, &ne, &ev) != TCL_OK || ne != n) {
	return 0;
    }
    for (k = 0; k < n; k++) {
	if (!TclTypeMNumOf(ev[k], &v) || v.isD) {
	    return 0;
	}
	out[k] = v.w;
    }
    return 1;
}

/*
 * v18m, étape 3 : les valeurs P[idx[e]] (puis leur sous-élément sub, un
 * rang, si sub >= 0) en nombres bruts : sur des cases (vue du champ, ou
 * liste de scalaires) à l'indice ; sur des objets, typés ou non, l'élément
 * puis son sous-élément. Un indice hors bornes : NULL (lindex rendrait
 * {}, la boucle ordinaire le dira).
 */
static MNum *
VecGatherNums(Tcl_Obj *P, const Tcl_WideInt *idx, Tcl_WideInt sub, Tcl_Size n,
	int asIs, const char **whyPtr)
{
    MNum *out = (MNum *) Tcl_Alloc(sizeof(MNum) * (size_t) (n + 1));
    Tcl_Obj *content = TCL_ANNOT_CONTENT(P), *col = NULL, **ev;
    TclType *lt = NULL;
    Tcl_Size e, len, cn;
    const unsigned char *data;
    size_t stride;
    int ckind, csize;

    if (TclIsAnnotated(P)) {
	TclAnnotInfo(P, &content, &lt, NULL, NULL);
    }
    if (Tcl_ListObjLength(NULL, content, &len) != TCL_OK) {
	*whyPtr = "a list read by index that is not a list";
	goto fail;
    }
    for (e = 0; e < n; e++) {
	if (idx[e] < 0 || idx[e] >= len) {
	    *whyPtr = "an index out of the list (lindex would give {})";
	    goto fail;
	}
    }
    /* des cases */
    if (lt != NULL && lt->kind == TCLT_LIST && lt->elem != NULL
	    && TclCompactData(content, lt->elem, &cn) != NULL) {
	if (sub >= 0 && lt->elem->kind == TCLT_PRODUCT
		&& sub < lt->elem->nfields
		&& (col = TclCompactFieldColumn(content, sub, lt)) != NULL) {
	    Tcl_IncrRefCount(col);
	} else if (sub < 0) {
	    col = content;
	    Tcl_IncrRefCount(col);
	}
	if (col != NULL) {
	    int ok = TclCompactScalarInfo(col, &cn, &data, &stride, &ckind,
		    &csize) && cn == len;

	    for (e = 0; ok && e < n; e++) {
		ok = TclTypeVecCellNum(data + (size_t) idx[e] * stride, ckind, csize,
			&out[e]);
	    }
	    Tcl_DecrRefCount(col);
	    if (ok) {
		return out;
	    }
	}
    }
    /* des objets */
    if (Tcl_ListObjGetElements(NULL, content, &len, &ev) != TCL_OK) {
	*whyPtr = "a list read by index that is not a list";
	goto fail;
    }
    for (e = 0; e < n; e++) {
	Tcl_Obj *v = ev[idx[e]];

	if (sub >= 0 && (Tcl_ListObjIndex(NULL, TCL_ANNOT_CONTENT(v), sub, &v)
		!= TCL_OK || v == NULL)) {
	    *whyPtr = "a sub-element that is missing";
	    goto fail;
	}
	if (!TclTypeMNumOf(v, &out[e]) || (asIs && !TclTypeMCanonText(v))) {
	    *whyPtr = "a value read by index that is not a number (in "
		    "canonical form)";
	    goto fail;
	}
    }
    return out;

  fail:
    Tcl_Free(out);
    return NULL;
}

/* le corps lit-il la variable v elle-même (pas seulement ses chemins) ? */
static int
VecBodyReads(const VecScriptEntry *ce, Tcl_Obj *v)
{
    int i;

    for (i = 0; i < ce->g.nnames; i++) {
	if (strcmp(Tcl_GetString(ce->g.names[i]), Tcl_GetString(v)) == 0) {
	    return 1;
	}
    }
    return 0;
}

static MNum *
VecColumnNums(Tcl_Interp *interp, Tcl_Obj *list, Tcl_Obj *ix, Tcl_Size n,
	int asIs, const char **whyPtr)
{
    MNum *out = (MNum *) Tcl_Alloc(sizeof(MNum) * (size_t) (n + 1));
    Tcl_Obj *content = NULL, *col = NULL, *cc, **ev;
    Tcl_Size fIdx = -1;
    TclType *lt = NULL, *et;
    Tcl_Size e, ne, cn;
    const unsigned char *data;
    size_t stride;
    int ckind, csize;
    Tcl_DString pd;

    if (!TclIsAnnotated(list)
	    || TclAnnotInfo(list, &content, &lt, NULL, NULL) != 1
	    || lt == NULL || lt->kind != TCLT_LIST || lt->elem == NULL) {
	*whyPtr = "a path read on the elements of an untyped list";
	goto fail;
    }
    et = lt->elem;
    {
	const char *nm = Tcl_GetString(ix);

	if (et->kind == TCLT_PRODUCT) {
	    fIdx = TclTypeFieldIndex(et, nm);
	}
	if (fIdx < 0 && *nm >= '0' && *nm <= '9'
		&& strspn(nm, "0123456789") == strlen(nm)) {
	    fIdx = (Tcl_Size) atol(nm);
	}
    }
    /* des cases de produits : la vue du champ, lue à son pas */
    if (fIdx >= 0 && et->kind == TCLT_PRODUCT && fIdx < et->nfields
	    && TclCompactData(content, et, &cn) != NULL && cn == n
	    && (col = TclCompactFieldColumn(content, fIdx, lt)) != NULL) {
	Tcl_IncrRefCount(col);
	cc = col;
	goto cells;
    }
    /* des objets : un champ par rang, en un passage */
    if (TclCompactData(content, et, &cn) == NULL && !TclIsCompactView(content)
	    && (et->kind == TCLT_PRODUCT || et->kind == TCLT_LIST)) {
	Tcl_Size f = fIdx;

	if (f >= 0 && (et->kind != TCLT_PRODUCT || f < et->nfields)
		&& Tcl_ListObjGetElements(NULL, content, &ne, &ev) == TCL_OK
		&& ne == n) {
	    for (e = 0; e < n; e++) {
		Tcl_Obj *fv;

		if (Tcl_ListObjIndex(NULL, TCL_ANNOT_CONTENT(ev[e]), f, &fv)
			!= TCL_OK || fv == NULL || !TclTypeMNumOf(fv, &out[e])
			|| (asIs && !TclTypeMCanonText(fv))) {
		    *whyPtr = "a field that is not a number (in canonical form)";
		    goto fail;
		}
	    }
	    return out;
	}
    }
    /* sinon : la lecture du chemin */
    Tcl_DStringInit(&pd);
    Tcl_DStringAppend(&pd, "*.", 2);
    Tcl_DStringAppend(&pd, Tcl_GetString(ix), -1);
    if (TclTypePathRead(interp, list, Tcl_DStringValue(&pd), &col) != TCL_OK) {
	Tcl_DStringFree(&pd);
	Tcl_ResetResult(interp);
	*whyPtr = "a path read that fails on the list (the loop will say why)";
	goto fail;
    }
    Tcl_DStringFree(&pd);
    /* (PathRead rend col avec une référence) */
    cc = TCL_ANNOT_CONTENT(col);
  cells:
    if (TclCompactScalarInfo(cc, &cn, &data, &stride, &ckind, &csize)
	    && cn == n) {
	/* des cases : lues à leur pas */
	for (e = 0; e < n; e++) {
	    const unsigned char *q = data + (size_t) e * stride;

	    if (ckind == 2) {
		out[e].isD = 1;
		if (csize == 8) {
		    memcpy(&out[e].d, q, 8);
		} else {
		    float fl;

		    memcpy(&fl, q, 4);
		    out[e].d = fl;
		}
	    } else {
		Tcl_WideInt w = 0;

		out[e].isD = 0;
		switch (csize) {
		case 1:
		    w = (ckind == 0) ? (Tcl_WideInt) *(const signed char *) q
			    : (Tcl_WideInt) *q;
		    break;
		case 2: {
		    uint16_t u;

		    memcpy(&u, q, 2);
		    w = (ckind == 0) ? (Tcl_WideInt) (int16_t) u : u;
		    break;
		}
		case 4: {
		    uint32_t u;

		    memcpy(&u, q, 4);
		    w = (ckind == 0) ? (Tcl_WideInt) (int32_t) u : u;
		    break;
		}
		default: {
		    uint64_t u;

		    memcpy(&u, q, 8);
		    if (ckind == 1 && u > (uint64_t) INT64_MAX) {
			Tcl_DecrRefCount(col);
			*whyPtr = "an unsigned 64-bit field too large";
			goto fail;
		    }
		    w = (Tcl_WideInt) u;
		    break;
		}
		}
		out[e].w = w;
	    }
	}
	Tcl_DecrRefCount(col);
	return out;
    }
    if (Tcl_ListObjGetElements(NULL, cc, &ne, &ev) != TCL_OK || ne != n) {
	Tcl_DecrRefCount(col);
	*whyPtr = "a path read that is not one value per element";
	goto fail;
    }
    for (e = 0; e < n; e++) {
	if (!TclTypeMNumOf(ev[e], &out[e]) || (asIs && !TclTypeMCanonText(ev[e]))) {
	    Tcl_DecrRefCount(col);
	    *whyPtr = "a field that is not a number (in canonical form)";
	    goto fail;
	}
    }
    Tcl_DecrRefCount(col);
    return out;

  fail:
    Tcl_Free(out);
    return NULL;
}

/*
 * v18m : le corps flottant d'une entrée de la voie complexe sur n
 * éléments (par blocs s'il a des sous-calculs à sortir, sinon élément par
 * élément). dv : les variables (nnames + nh), entrées et valeurs de départ
 * déjà posées ; dcol[i] : la colonne de doubles de la variable i, ou NULL ;
 * dld : les variables à colonne (nld) ; vars : les valeurs fixes (MNum,
 * lues par TclTypeMDRunBlock). 1 : fait (les variables écrites dans dv) ; 0 : un
 * élément refuse (non fini, division par zéro...).
 */
typedef struct VecDxWork {
    double *scratch, *hmem;
    double **bcols;
} VecDxWork;

static void
VecDxWorkInit(VecDxWork *w, const VecScriptEntry *ce)
{
    w->scratch = (double *) Tcl_Alloc(sizeof(double)
	    * (size_t) (ce->hDepth + 1) * MD_BLK);
    w->hmem = (double *) Tcl_Alloc(sizeof(double)
	    * (size_t) (ce->nh + 1) * MD_BLK);
    w->bcols = (double **) Tcl_Alloc(sizeof(double *)
	    * (size_t) (ce->g.nnames + 1));
}

static void
VecDxWorkFree(VecDxWork *w)
{
    Tcl_Free(w->scratch);
    Tcl_Free(w->hmem);
    Tcl_Free(w->bcols);
}

static int
VecDxRun(const VecScriptEntry *ce, VecDxWork *w, Tcl_Size n, double *dv,
	double *const *dcol, const int *dld, int nld, const MNum *vars,
	const char **progPtr)
{
    const MProg *gp = &ce->g;
    Tcl_Size e;
    int i, q;

    if (ce->nh > 0 && !TclTypeVecEnv(VEC_ENV_NOBLOCK)) {
	/* par blocs : les sous-calculs dans des colonnes, puis le résidu
	 * élément par élément (ou s = s op T d'un trait) */
	double *hmem = w->hmem;
	unsigned char bad[MD_BLK];
	Tcl_Size st0;
	int h;

	*progPtr = "blocks";
	for (st0 = 0; st0 < n; st0 += MD_BLK) {
	    int nb = (n - st0 > MD_BLK) ? MD_BLK : (int) (n - st0), b;

	    for (i = 0; i < gp->nnames; i++) {
		w->bcols[i] = (dcol[i] != NULL) ? dcol[i] + st0 : NULL;
	    }
	    memset(bad, 0, (size_t) nb);
	    for (h = 0; h < ce->nh; h++) {
		TclTypeMDRunBlock(&ce->hp[h], w->bcols, vars, nb, w->scratch, bad,
			hmem + (size_t) h * MD_BLK);
	    }
	    if (memchr(bad, 1, (size_t) nb) != NULL) {
		return 0;
	    }
	    if (ce->accW >= 0) {
		/* les T du bloc sont finis : un cumul qui devient infini ou
		 * NaN le reste (inf + T, inf * T, NaN...), le contrôle se fait
		 * donc à la fin du bloc */
		double acc = dv[ce->accW];
		const double *t = hmem + (size_t) ce->accH * MD_BLK;

		switch (ce->accOp) {
		case MD_ADD:
		    for (b = 0; b < nb; b++) {
			acc += t[b];
		    }
		    break;
		case MD_SUB:
		    for (b = 0; b < nb; b++) {
			acc -= t[b];
		    }
		    break;
		default:
		    for (b = 0; b < nb; b++) {
			acc *= t[b];
		    }
		    break;
		}
		if (isnan(acc) || isinf(acc)) {
		    return 0;
		}
		dv[ce->accW] = acc;
		continue;
	    }
	    for (b = 0; b < nb; b++) {
		for (q = 0; q < nld; q++) {
		    dv[dld[q]] = dcol[dld[q]][st0 + b];
		}
		for (h = 0; h < ce->nh; h++) {
		    dv[gp->nnames + h] = hmem[(size_t) h * MD_BLK + b];
		}
		if (!TclTypeMDXRun(&ce->dres, dv)) {
		    return 0;
		}
	    }
	}
	return 1;
    }
    *progPtr = "float";
    for (e = 0; e < n; e++) {
	for (q = 0; q < nld; q++) {
	    dv[dld[q]] = dcol[dld[q]][e];
	}
	if (!TclTypeMDXRun(&ce->dx, dv)) {
	    return 0;
	}
    }
    return 1;
}

static int
VecScriptRun(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[],
	const char **whyPtr, Tcl_Size *nPtr, const char **progPtr)
{
    Tcl_Obj **lists = NULL, ***elems = NULL, **saved = NULL;
    Tcl_Size nl = (objc - 2) / 2, n = -1, k, e, npaths = 0;
    MNum **colnum = NULL;
    Tcl_Obj **vnames = NULL;	/* v18m : les noms des variables de boucle */
    int *loopOf = NULL, *written, i, rc = TCL_CONTINUE, root, asIs;
    double *dv = NULL, **dcol = NULL;	/* v18m : le programme flottant */
    MNum **lnum = NULL;		/* v18m : listes de boucle en cases */
    int *dld = NULL, useMl;
    MNum *vars = NULL;
    const MProg *gp;
    VecScriptEntry *ce;

    if (objc < 4 || (objc % 2) != 0) {
	return TCL_CONTINUE;
    }
    for (k = 0; k < nl; k++) {
	Tcl_Size len;

	/* d'abord le moins cher : assez d'éléments (le plus petit seuil ;
	 * celui de la forme du corps vient ensuite), même longueur */
	if (Tcl_ListObjLength(NULL, TCL_ANNOT_CONTENT(objv[2 + 2 * k]), &len)
		!= TCL_OK || len < VEC_MIN_INDEX || (n >= 0 && len != n)) {
	    return TCL_CONTINUE;
	}
	n = len;
    }
    ce = VecScriptGet(interp, objv[objc - 1]);
    if (ce->why != NULL) {
	*whyPtr = ce->why;
	return TCL_CONTINUE;
    }
    {
	/* v18m : le seuil le plus bas que la forme du corps permet (le
	 * calcul exact vient plus loin) : refusé ici, sans rien copier */
	Tcl_Size low = (ce->npaths == 0) ? VEC_MIN : VEC_MIN_INDEX;

	for (k = 0; k < ce->npaths; k++) {
	    if (!(ce->pidx != NULL && ce->pidx[k].nv >= 0)
		    && low < VEC_MIN_OBJ) {
		low = VEC_MIN_OBJ;
	    }
	}
	if (n < low) {
	    *whyPtr = "short lists";
	    return TCL_CONTINUE;
	}
    }
    n = -1;
    gp = &ce->g;
    root = ce->root;
    asIs = ce->asIs;
    written = ce->written;
    npaths = ce->npaths;
    /* les listes : une variable simple chacune, même longueur ; puis
     * (v18m) une colonne par lecture de chemin $a(x) */
    lists = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) nl);
    elems = (Tcl_Obj ***) Tcl_Alloc(sizeof(Tcl_Obj **) * (size_t) nl);
    lnum = (MNum **) Tcl_Alloc(sizeof(MNum *) * (size_t) nl);
    memset(lnum, 0, sizeof(MNum *) * (size_t) nl);
    memset(lists, 0, sizeof(Tcl_Obj *) * (size_t) nl);
    vnames = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) nl);
    memset(vnames, 0, sizeof(Tcl_Obj *) * (size_t) nl);
    for (k = 0; k < nl; k++) {
	Tcl_Obj **vv, *vname;
	Tcl_Size nv, len;
	int readsVar;

	lists[k] = NULL;
	elems[k] = NULL;
	if (Tcl_ListObjGetElements(NULL, objv[1 + 2 * k], &nv, &vv) != TCL_OK
		|| nv != 1) {
	    *whyPtr = "one simple untraced variable per list";
	    goto done;
	}
	/* (le nom tenu à part, une fois : la recherche d'une variable peut
	 * changer la représentation de la liste des noms et libérer vv[0] ;
	 * la relire ensuite la ferait aller et venir) */
	vname = Tcl_NewStringObj(Tcl_GetString(vv[0]), -1);
	Tcl_IncrRefCount(vname);
	vnames[k] = vname;
	if (!TclTypeVecPlainVar(interp, vname)) {
	    *whyPtr = "one simple untraced variable per list";
	    goto done;
	}
	readsVar = VecBodyReads(ce, vname);
	/* v18m : les éléments seulement si le corps lit la variable ; sinon
	 * (une variable lue par ses chemins, ou absente) le dernier suffit,
	 * et une liste en cases n'est ni copiée ni éclatée en objets */
	if (readsVar && TclTypeOpsMode() != TCL_TYPE_OPS_OFF) {
	    /* v18m : une liste de scalaires en cases se lit comme une
	     * colonne, sans éclater la liste en objets */
	    const unsigned char *cd;
	    Tcl_Size cl, e2;
	    size_t cs;
	    int ck, cz;

	    if (TclCompactScalarInfo(TCL_ANNOT_CONTENT(objv[2 + 2 * k]), &cl,
		    &cd, &cs, &ck, &cz)) {
		MNum *a;
		int okc = 1;

		if (n >= 0 && cl != n) {
		    *whyPtr = "lists of one length";
		    goto done;
		}
		a = (MNum *) Tcl_Alloc(sizeof(MNum) * (size_t) (cl > 0 ? cl : 1));
		for (e2 = 0; okc && e2 < cl; e2++) {
		    okc = TclTypeVecCellNum(cd + (size_t) e2 * cs, ck, cz, &a[e2]);
		}
		if (okc) {
		    lnum[k] = a;
		    lists[k] = objv[2 + 2 * k];
		    Tcl_IncrRefCount(lists[k]);
		    n = cl;
		    continue;
		}
		Tcl_Free(a);
	    } else {
		/* un lseq d'entiers : par son début et son pas */
		Tcl_Obj *c0 = TCL_ANNOT_CONTENT(objv[2 + 2 * k]);

		if (c0->typePtr != NULL
			&& strcmp(c0->typePtr->name, "arithseries") == 0
			&& Tcl_ListObjLength(NULL, c0, &cl) == TCL_OK
			&& cl > 0 && (n < 0 || cl == n)) {
		    Tcl_WideInt *w = (Tcl_WideInt *) Tcl_Alloc(
			    sizeof(Tcl_WideInt) * (size_t) cl);

		    if (VecIntSeq(c0, cl, w)) {
			MNum *a = (MNum *) Tcl_Alloc(sizeof(MNum) * (size_t) cl);

			for (e2 = 0; e2 < cl; e2++) {
			    a[e2].isD = 0;
			    a[e2].w = w[e2];
			}
			Tcl_Free(w);
			lnum[k] = a;
			lists[k] = objv[2 + 2 * k];
			Tcl_IncrRefCount(lists[k]);
			n = cl;
			continue;
		    }
		    Tcl_Free(w);
		}
	    }
	}
	if (readsVar) {
	    /* v18m : une liste est partagée (TclListObjCopy), pas recopiée
	     * élément par élément */
	    lists[k] = TclHasInternalRep(objv[2 + 2 * k], &tclListType)
		    ? TclListObjCopy(NULL, objv[2 + 2 * k])
		    : Tcl_DuplicateObj(objv[2 + 2 * k]);
	    Tcl_IncrRefCount(lists[k]);
	    if (Tcl_ListObjGetElements(NULL, lists[k], &len, &elems[k])
		    != TCL_OK || (n >= 0 && len != n)) {
		*whyPtr = "lists of one length";
		goto done;
	    }
	} else {
	    lists[k] = objv[2 + 2 * k];
	    Tcl_IncrRefCount(lists[k]);
	    if (Tcl_ListObjLength(NULL, TCL_ANNOT_CONTENT(lists[k]), &len)
		    != TCL_OK || (n >= 0 && len != n)) {
		*whyPtr = "lists of one length";
		goto done;
	    }
	}
	n = len;
    }
    /*
     * v18m : le seuil selon la forme du corps (mesuré : en dessous, la
     * boucle ordinaire est aussi rapide ou plus) : un corps sans chemin,
     * VEC_MIN ; une lecture par indice sur une liste typée, VEC_MIN_INDEX ;
     * sur une liste non typée, ou des champs d'objets, VEC_MIN_OBJ ; des
     * champs en cases, VEC_MIN. Le plus grand des seuils du corps.
     */
    {
	Tcl_Size minN = (npaths == 0) ? VEC_MIN : VEC_MIN_INDEX, need;

	for (k = 0; k < npaths; k++) {
	    if (ce->pidx != NULL && ce->pidx[k].nv >= 0) {
		Tcl_Obj *Pv = Tcl_ObjGetVar2(interp, ce->pvar[k], NULL, 0);

		need = (Pv != NULL && TclIsAnnotated(Pv)) ? VEC_MIN_INDEX
			: VEC_MIN_OBJ;
		if (Pv == NULL) {
		    Tcl_ResetResult(interp);
		}
	    } else {
		Tcl_Size j2;

		need = VEC_MIN_OBJ;
		for (j2 = 0; j2 < nl; j2++) {
		    if (strcmp(Tcl_GetString(vnames[j2]),
			    Tcl_GetString(ce->pvar[k])) == 0) {
			Tcl_Obj *c2 = TCL_ANNOT_CONTENT(objv[2 + 2 * j2]);

			if (TclIsCompact(c2) || TclIsCompactView(c2)) {
			    need = VEC_MIN;
			}
		    }
		}
	    }
	    if (need > minN) {
		minN = need;
	    }
	}
	if (n < minN) {
	    *whyPtr = "short lists";
	    goto done;
	}
    }
    /* les colonnes : une par chemin, puis (v18m) une par liste de boucle
     * en cases (colnum[npaths + k]) */
    colnum = (MNum **) Tcl_Alloc(sizeof(MNum *) * (size_t) (npaths + nl + 1));
    memset(colnum, 0, sizeof(MNum *) * (size_t) (npaths + nl + 1));
    for (k = 0; k < nl; k++) {
	colnum[npaths + k] = lnum[k];
	lnum[k] = NULL;
    }
    for (k = 0; k < npaths; k++) {
	/* v18m : vecPk lit $a(chemin) ; a parcourt la liste j : la colonne
	 * se lit une fois, en nombres bruts (VecColumnNums) */
	Tcl_Obj *vn = ce->pvar[k], *ix = ce->pix[k], *vk;
	Tcl_Size j;
	if (ce->pidx != NULL && ce->pidx[k].nv >= 0) {
	    /* v18m, étape 3 : [lindex $P IDX ?K?], IDX = a·i + b ?% m? */
	    const VecIdx *xi = &ce->pidx[k];
	    Tcl_Obj *Pobj, *iv;
	    Tcl_WideInt a1 = 0, b = xi->c, m = 0, sub = -1, t, *iseq = NULL,
		    *idx;
	    int q, loopK = -1;
	    MNum mv;

	    for (j = 0; j < nl; j++) {
		vk = vnames[j];
		if (strcmp(Tcl_GetString(vk), Tcl_GetString(vn)) == 0) {
		    *whyPtr = "a list read by index that is a loop variable";
		    goto done;
		}
	    }
	    for (q = 0; q < xi->nv; q++) {
		for (j = 0; j < nl; j++) {
		    vk = vnames[j];
		    if (strcmp(Tcl_GetString(vk), Tcl_GetString(xi->var[q]))
			    == 0) {
			break;
		    }
		}
		if (j < nl) {
		    if (loopK >= 0) {
			*whyPtr = "an index on two loop variables";
			goto done;
		    }
		    loopK = (int) j;
		    a1 = xi->coef[q];
		} else {
		    /* une variable fixe : un entier, lu maintenant */
		    iv = Tcl_ObjGetVar2(interp, xi->var[q], NULL, 0);
		    if (iv == NULL || !TclTypeMNumOf(iv, &mv) || mv.isD
			    || __builtin_mul_overflow(xi->coef[q], mv.w, &t)
			    || __builtin_add_overflow(b, t, &b)) {
			Tcl_ResetResult(interp);
			*whyPtr = "an index variable that is not an integer";
			goto done;
		    }
		}
	    }
	    if (xi->mod == 1) {
		m = xi->modLit;
	    } else if (xi->mod == 2) {
		iv = Tcl_ObjGetVar2(interp, xi->modVar, NULL, 0);
		if (iv == NULL || !TclTypeMNumOf(iv, &mv) || mv.isD || mv.w <= 0) {
		    Tcl_ResetResult(interp);
		    *whyPtr = "a modulus that is not a positive integer";
		    goto done;
		}
		m = mv.w;
	    }
	    sub = ce->psub[k];
	    Pobj = Tcl_ObjGetVar2(interp, vn, NULL, 0);
	    if (Pobj == NULL) {
		Tcl_ResetResult(interp);
		*whyPtr = "a list read by index that does not exist";
		goto done;
	    }
	    idx = (Tcl_WideInt *) Tcl_Alloc(sizeof(Tcl_WideInt) * (size_t) n);
	    if (loopK >= 0) {
		iseq = (Tcl_WideInt *) Tcl_Alloc(sizeof(Tcl_WideInt)
			* (size_t) n);
		if (!VecIntSeq(objv[2 + 2 * loopK], n, iseq)) {
		    Tcl_Free(iseq);
		    Tcl_Free(idx);
		    *whyPtr = "an index on a loop variable that is not an "
			    "integer";
		    goto done;
		}
	    }
	    for (e = 0; e < n; e++) {
		Tcl_WideInt x = b;

		if (iseq != NULL && (__builtin_mul_overflow(a1, iseq[e], &t)
			|| __builtin_add_overflow(x, t, &x))) {
		    break;
		}
		if (m > 0) {
		    x %= m;		/* le signe du diviseur, comme expr */
		    if (x < 0) {
			x += m;
		    }
		}
		idx[e] = x;
	    }
	    if (iseq != NULL) {
		Tcl_Free(iseq);
	    }
	    if (e < n) {
		Tcl_Free(idx);
		*whyPtr = "an index that overflows";
		goto done;
	    }
	    colnum[k] = VecGatherNums(Pobj, idx, sub, n, asIs, whyPtr);
	    Tcl_Free(idx);
	    if (colnum[k] == NULL) {
		goto done;
	    }
	    continue;
	}
	for (j = 0; j < nl; j++) {
	    vk = vnames[j];
	    if (strcmp(Tcl_GetString(vk), Tcl_GetString(vn)) == 0) {
		break;
	    }
	}
	if (j == nl) {
	    *whyPtr = "a path read on a variable that is not a loop variable";
	    goto done;
	}
	/* (la liste reçue, pas sa copie : une copie peut perdre ses cases) */
	if ((colnum[k] = VecColumnNums(interp, objv[2 + 2 * j], ix, n, asIs,
		whyPtr)) == NULL) {
	    goto done;
	}
    }
    /* les variables du corps */
    vars = (MNum *) Tcl_Alloc(sizeof(MNum) * (size_t) (gp->nnames + 1));
    loopOf = (int *) Tcl_Alloc(sizeof(int) * (size_t) (gp->nnames + 1));
    saved = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) (gp->nnames + 1));
    memset(vars, 0, sizeof(MNum) * (size_t) (gp->nnames + 1));
    memset(saved, 0, sizeof(Tcl_Obj *) * (size_t) (gp->nnames + 1));
    for (i = 0; i < gp->nnames; i++) {
	Tcl_Obj *name = gp->names[i], *cur;

	saved[i] = NULL;
	loopOf[i] = -1;
	for (k = 0; k < nl; k++) {
	    Tcl_Obj *vn;

	    vn = vnames[k];
	    if (strcmp(Tcl_GetString(vn), Tcl_GetString(name)) == 0) {
		loopOf[i] = (int) k;
	    }
	}
	if (ce->colOf[i] >= 0) {
	    loopOf[i] = (int) (nl + ce->colOf[i]);	/* une colonne */
	}
	if (loopOf[i] >= 0 && loopOf[i] < nl
		&& colnum[npaths + loopOf[i]] != NULL) {
	    /* v18m : la liste en cases, lue comme une colonne ; la
	     * variable prend son dernier élément à la fin (comme une
	     * variable de boucle absente du corps) */
	    loopOf[i] = (int) (nl + npaths + loopOf[i]);
	}
	if (loopOf[i] >= nl) {
	    continue;
	}
	if (!TclTypeVecPlainVar(interp, name) && !(written[i]
		&& VecNumericContract(interp, name))) {
	    *whyPtr = "a variable traced, or typed beyond a plain number";
	    goto done;
	}
	if (loopOf[i] >= 0) {
	    continue;
	}
	/* v18m : sans le chemin d'erreur de Tcl_ObjGetVar2 (une variable
	 * absente, un temporaire, construisait un code d'erreur) */
	{
	    Var *vp, *ap = NULL;

	    vp = TclObjLookupVarEx(interp, name, NULL, 0, NULL, 0, 0, &ap);
	    if (vp == NULL || TclIsVarUndefined(vp)) {
		cur = NULL;
	    } else if (TclIsVarDirectReadable(vp) && ap == NULL) {
		cur = vp->value.objPtr;
	    } else {
		cur = Tcl_ObjGetVar2(interp, name, NULL, 0);
	    }
	    Tcl_ResetResult(interp);
	}
	if (cur != NULL) {
	    saved[i] = cur;
	    Tcl_IncrRefCount(cur);
	    if (!TclTypeMNumOf(cur, &vars[i]) || (asIs && !TclTypeMCanonText(cur))) {
		*whyPtr = "a variable that is not a number (in canonical "
			"form)";
		goto done;
	    }
	} else if (!ce->temp[i]) {
	    *whyPtr = "a variable read before it exists";
	    goto done;
	}
	if (ce->isInt[i] && cur != NULL && vars[i].isD) {
	    *whyPtr = "incr: a variable that is not an integer";
	    goto done;
	}
    }
    /*
     * v18m : le programme flottant quand toutes les entrées sont des
     * doubles (colonnes, éléments, valeurs fixes et de départ) : les
     * colonnes converties une fois en tableaux de doubles, puis le corps
     * sur des doubles, sans MNum. Sinon le programme linéaire (TclTypeMLRun), ou
     * l'arbre (TclTypeMEval) ; tous trois donnent le même résultat.
     */
    if (ce->dxOK && !TclTypeVecEnv(VEC_ENV_NOLINEAR)) {
	int okD = 1, nld = 0;

	dv = (double *) Tcl_Alloc(sizeof(double)
		* (size_t) (gp->nnames + ce->nh + 1));
	dcol = (double **) Tcl_Alloc(sizeof(double *)
		* (size_t) (gp->nnames + 1));
	dld = (int *) Tcl_Alloc(sizeof(int) * (size_t) (gp->nnames + 1));
	memset(dcol, 0, sizeof(double *) * (size_t) (gp->nnames + 1));
	for (i = 0; okD && i < gp->nnames; i++) {
	    dv[i] = 0.0;
	    if (loopOf[i] >= 0) {
		double *a = (double *) Tcl_Alloc(sizeof(double)
			* (size_t) (n > 0 ? n : 1));

		dcol[i] = a;
		dld[nld++] = i;
		if (loopOf[i] >= nl) {
		    const MNum *c = colnum[loopOf[i] - nl];

		    for (e = 0; e < n; e++) {
			if (c[e].isD != 1) {
			    okD = 0;
			    break;
			}
			a[e] = c[e].d;
		    }
		} else {
		    Tcl_Obj *const *el = elems[loopOf[i]];

		    for (e = 0; e < n; e++) {
			MNum m;

			if (!TclTypeMNumOf(el[e], &m) || m.isD != 1
				|| (asIs && !TclTypeMCanonText(el[e]))) {
			    okD = 0;
			    break;
			}
			a[e] = m.d;
		    }
		}
	    } else if (saved[i] != NULL) {
		if (vars[i].isD != 1) {
		    okD = 0;
		}
		dv[i] = vars[i].d;
	    } else if (!ce->temp[i]) {
		okD = 0;
	    }
	}
	if (okD) {
	    VecDxWork w;

	    VecDxWorkInit(&w, ce);
	    okD = VecDxRun(ce, &w, n, dv, dcol, dld, nld, vars, progPtr);
	    VecDxWorkFree(&w);
	    if (!okD) {
		*whyPtr = "an element errs (overflow, division by zero...)";
		goto done;
	    }
	}
	if (okD) {
	    for (i = 0; i < gp->nnames; i++) {
		if (written[i]) {
		    vars[i].isD = 1;
		    vars[i].d = dv[i];
		}
	    }
	    goto loopDone;
	}
    }
    useMl = ce->mlOK && !TclTypeVecEnv(VEC_ENV_NOLINEAR);
    *progPtr = useMl ? "linear" : "tree";
    /* la boucle, en nombres bruts */
    for (e = 0; e < n; e++) {
	MNum out;

	for (i = 0; i < gp->nnames; i++) {
	    if (loopOf[i] >= nl) {
		vars[i] = colnum[loopOf[i] - nl][e];	/* v18m : colonne */
		continue;
	    }
	    if (loopOf[i] >= 0 && (!TclTypeMNumOf(elems[loopOf[i]][e], &vars[i])
		    || (asIs && !TclTypeMCanonText(elems[loopOf[i]][e])))) {
		*whyPtr = "an element that is not a number (in canonical "
			"form)";
		goto done;
	    }
	}
	if (!(useMl ? TclTypeMLRun(&ce->ml, vars) : TclTypeMEval(gp, root, vars, &out))) {
	    *whyPtr = "an element errs (overflow, division by zero...)";
	    goto done;
	}

    }
  loopDone:
    /* la fin : les variables écrites par leurs contrats, les variables de
     * boucle à leur dernier élément ; un refus remet tout */
    for (i = 0; i < gp->nnames; i++) {
	Tcl_Obj *v;

	if (loopOf[i] >= nl) {
	    continue;			/* une colonne : pas une variable */
	}
	if (written[i]) {
	    v = vars[i].isD ? Tcl_NewDoubleObj(vars[i].d)
		    : Tcl_NewWideIntObj(vars[i].w);
	} else if (loopOf[i] >= 0) {
	    v = elems[loopOf[i]][n - 1];
	} else {
	    continue;
	}
	if (Tcl_ObjSetVar2(interp, gp->names[i], NULL, v, 0) == NULL) {
	    int j;

	    for (j = 0; j < i; j++) {
		if (written[j] || (loopOf[j] >= 0 && loopOf[j] < nl)) {
		    if (saved[j] != NULL) {
			Tcl_ObjSetVar2(interp, gp->names[j], NULL, saved[j], 0);
		    } else {
			Tcl_UnsetVar2(interp, Tcl_GetString(gp->names[j]), NULL,
				0);
		    }
		}
	    }
	    Tcl_ResetResult(interp);
	    *whyPtr = "a final write refused (a contract)";
	    goto done;
	}
    }
    /* une variable de boucle absente du corps prend aussi son dernier
     * élément */
    for (k = 0; k < nl; k++) {
	Tcl_Obj *vn;

	vn = vnames[k];
	for (i = 0; i < gp->nnames; i++) {
	    if (loopOf[i] == (int) k) {
		break;
	    }
	}
	if (i == gp->nnames) {
	    Tcl_Obj *last = NULL;

	    if (elems[k] != NULL) {
		last = elems[k][n - 1];
		Tcl_IncrRefCount(last);
	    } else if (!TclIsAnnotated(lists[k])
		    || TclTypePathRead(interp, lists[k], "end", &last)
		    != TCL_OK) {
		/* (le dernier élément, typé comme la boucle le donnerait ;
		 * PathRead le rend avec une référence) */
		Tcl_ResetResult(interp);
		last = NULL;
		Tcl_ListObjIndex(NULL, lists[k], n - 1, &last);
		if (last != NULL) {
		    Tcl_IncrRefCount(last);
		}
	    }
	    if (last != NULL) {
		Tcl_ObjSetVar2(interp, vn, NULL, last, 0);
		Tcl_DecrRefCount(last);
	    }
	}
    }
    Tcl_ResetResult(interp);
    *nPtr = n;
    rc = TCL_OK;

  done:
    if (dcol != NULL) {
	for (i = 0; i < gp->nnames; i++) {
	    if (dcol[i] != NULL) {
		Tcl_Free(dcol[i]);
	    }
	}
	Tcl_Free(dcol);
	Tcl_Free(dv);
	Tcl_Free(dld);
    }
    if (saved != NULL) {
	for (i = 0; i < gp->nnames; i++) {
	    if (saved[i] != NULL) {
		Tcl_DecrRefCount(saved[i]);
	    }
	}
	Tcl_Free(saved);
    }
    if (colnum != NULL) {
	for (k = 0; k < npaths + nl; k++) {
	    if (colnum[k] != NULL) {
		Tcl_Free(colnum[k]);
	    }
	}
	Tcl_Free(colnum);
    }
    if (lnum != NULL) {
	for (k = 0; k < nl; k++) {
	    if (lnum[k] != NULL) {
		Tcl_Free(lnum[k]);
	    }
	}
	Tcl_Free(lnum);
    }
    if (vnames != NULL) {
	for (k = 0; k < nl; k++) {
	    if (vnames[k] != NULL) {
		Tcl_DecrRefCount(vnames[k]);
	    }
	}
	Tcl_Free(vnames);
    }
    if (lists != NULL) {
	for (k = 0; k < nl; k++) {
	    if (lists[k] != NULL) {
		Tcl_DecrRefCount(lists[k]);
	    }
	}
	Tcl_Free(lists);
	Tcl_Free(elems);
    }
    if (vars != NULL) {
	Tcl_Free(vars);
	Tcl_Free(loopOf);
    }
    return rc;
}

static int VecBodyForm(Tcl_Interp *interp, int isLmap, Tcl_Obj *body,
	Tcl_Obj **exprPtr, Tcl_Obj **foldPtr, int *assignPtr);

/* le corps a-t-il une forme que type map prend (VecBodyForm) ? */
static int
VecTypemapForm(Tcl_Interp *interp, Tcl_Obj *body)
{
    Tcl_Obj *ex = NULL, *fv = NULL;
    int assign = 0, ok;

    ok = VecBodyForm(interp, 0, body, &ex, &fv, &assign);
    if (ex != NULL) {
	TclDiscard(ex);
    }
    if (fv != NULL) {
	TclDiscard(fv);
    }
    return ok;
}

static int
VecScriptLoop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    MapRep rep, *save;
    MapLog *l;
    const char *why = NULL, *prog = "tree";
    Tcl_Size n = 0;
    int rc;

    if (isLmap || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || TclTypeVecEnv(VEC_ENV_NOVECLOOP)
	    || TclTypeVecEnv(VEC_ENV_NOSCRIPTLOOP)) {
	return TCL_CONTINUE;
    }
    l = TclTypeMapRepEnter(interp, &rep, &save, 0);
    rc = VecScriptRun(interp, objc, objv, &why, &n, &prog);
    TclTypeMapRepLeave(save);
    if (l != NULL) {
	if (rc == TCL_OK) {
	    rep.pass = "script";
	    rep.prog = prog;
	    rep.elements = n;
	    if (strcmp(prog, "blocks") == 0) {
		rep.blocks = n;
	    } else {
		rep.elementwise = n;
	    }
	    TclTypeMapLogAdd(interp, l, "foreach", &rep, NULL);
	} else if (why != NULL && !VecTypemapForm(interp, objv[objc - 1])) {
	    /* (un corps de la forme de type map : son relevé suffit) */
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    TclTypeMapLogAdd(interp, l, "foreach", NULL, why);
	    Tcl_RestoreInterpState(interp, st);
	}
	TclTypeMapRepFree(&rep);
    }
    return rc;
}

/*
 * v18m : les boucles imbriquées (point 3). Une boucle lmap dont le corps est
 *
 *	set s DÉPART ; … ; foreach x $L1 ?y $L2 …? {corps pur} ; set s
 *
 * (DÉPART un nombre écrit ou $v ; L1, L2… la variable de la boucle
 * extérieure, une ligne de sa liste, ou une liste fixe) : pour chaque
 * élément de la liste extérieure, la boucle intérieure est un pli du même
 * corps flottant (VecScriptGet, VecDxRun) sur une ligne de doubles. Les
 * lignes sont rassemblées une fois en un tableau de doubles, le corps
 * intérieur compilé une fois : ni interprète, ni objet par tour. C'est le
 * produit de matrices écrit lmap cb $T {set s 0.0; foreach x $ra y $cb
 * {set s [expr {$s + $x*$y}]}; set s}.
 */
#define NEST_MAXV 8
#define NEST_MIN 12		/* éléments en tout (lignes × colonnes) ;
				 * mesuré : 3×3 à égalité, 4×4 ×2,4 */

typedef struct VecNest {
    int ok;
    int refs, dead;		/* tenue pendant un appel : la case du corps
				 * peut être reprise (VecScriptGet du corps
				 * intérieur) et la libérer en cours */
    int ninit;
    Tcl_Obj *initName[NEST_MAXV], *initLit[NEST_MAXV], *initVar[NEST_MAXV];
    int nin;
    Tcl_Obj *inVar[NEST_MAXV], *inList[NEST_MAXV];
    Tcl_Obj *inner, *res;
} VecNest;

static void
VecNestFree(VecNest *nf)
{
    int k;

    if (nf == NULL) {
	return;
    }
    for (k = 0; k < nf->ninit; k++) {
	TclTypeDecrIf(nf->initName[k]);
	TclTypeDecrIf(nf->initLit[k]);
	TclTypeDecrIf(nf->initVar[k]);
    }
    for (k = 0; k < nf->nin; k++) {
	TclTypeDecrIf(nf->inVar[k]);
	TclTypeDecrIf(nf->inList[k]);
    }
    TclTypeDecrIf(nf->inner);
    TclTypeDecrIf(nf->res);
    Tcl_Free(nf);
}

/* un mot écrit tel quel (sans substitution) */
static Tcl_Obj *
NestLit(const Tcl_Token *t)
{
    if (t->type != TCL_TOKEN_SIMPLE_WORD) {
	return NULL;
    }
    return Tcl_NewStringObj(t[1].start, t[1].size);
}

/* un mot $nom (un scalaire, sans index) */
static Tcl_Obj *
NestVar(const Tcl_Token *t)
{
    if (t->type != TCL_TOKEN_WORD || t->numComponents != 2
	    || t[1].type != TCL_TOKEN_VARIABLE || t[1].numComponents != 1) {
	return NULL;
    }
    return Tcl_NewStringObj(t[2].start, t[2].size);
}

static int
NestIn(Tcl_Obj *const *v, int n, Tcl_Obj *name)
{
    int k;

    for (k = 0; k < n; k++) {
	if (strcmp(Tcl_GetString(v[k]), Tcl_GetString(name)) == 0) {
	    return k;
	}
    }
    return -1;
}

/* la forme du corps ; NULL si ce n'en est pas une */
static VecNest *
VecNestParse(Tcl_Interp *interp, const char *text, Tcl_Size len)
{
    VecNest *nf = (VecNest *) Tcl_Alloc(sizeof(VecNest));
    const char *p = text, *end = text + len;
    int phase = 0, ok = 1;

    memset(nf, 0, sizeof(VecNest));
    while (ok && p < end) {
	Tcl_Parse parse;
	const Tcl_Token *w[2 * NEST_MAXV + 2];
	const Tcl_Token *t;
	Tcl_Obj *c0 = NULL;
	int k;

	if (Tcl_ParseCommand(NULL, p, end - p, 0, &parse) != TCL_OK) {
	    ok = 0;
	    break;
	}
	p = parse.commandStart + parse.commandSize;
	if (parse.numWords == 0) {
	    Tcl_FreeParse(&parse);
	    continue;
	}
	if (parse.numWords > 2 * NEST_MAXV + 2) {
	    ok = 0;
	    Tcl_FreeParse(&parse);
	    break;
	}
	for (t = parse.tokenPtr, k = 0; k < parse.numWords; k++) {
	    w[k] = t;
	    t += t->numComponents + 1;
	}
	c0 = NestLit(w[0]);
	if (c0 == NULL) {
	    ok = 0;
	} else if (strcmp(Tcl_GetString(c0), "set") == 0
		&& parse.numWords == 3 && phase == 0
		&& nf->ninit < NEST_MAXV) {
	    /* set s DÉPART */
	    Tcl_Obj *nm = NestLit(w[1]), *lit = NestLit(w[2]),
		    *var = (lit == NULL) ? NestVar(w[2]) : NULL;

	    if (nm == NULL || (lit == NULL && var == NULL)
		    || strchr(Tcl_GetString(nm), '(') != NULL
		    || NestIn(nf->initName, nf->ninit, nm) >= 0) {
		ok = 0;
		TclTypeDecrIf(nm);
		TclTypeDecrIf(lit);
		TclTypeDecrIf(var);
	    } else {
		k = nf->ninit++;
		nf->initName[k] = nm;
		Tcl_IncrRefCount(nm);
		nf->initLit[k] = lit;
		nf->initVar[k] = var;
		if (lit != NULL) {
		    Tcl_IncrRefCount(lit);
		}
		if (var != NULL) {
		    Tcl_IncrRefCount(var);
		}
	    }
	} else if (strcmp(Tcl_GetString(c0), "foreach") == 0 && phase == 0
		&& parse.numWords >= 4 && parse.numWords % 2 == 0
		&& nf->ninit > 0) {
	    /* foreach x $L1 ?y $L2? {corps} */
	    for (k = 1; ok && k < parse.numWords - 1; k += 2) {
		Tcl_Obj *v = NestLit(w[k]), *l = NestVar(w[k + 1]);
		Tcl_Size nv;

		if (v == NULL || l == NULL
			|| Tcl_ListObjLength(NULL, v, &nv) != TCL_OK || nv != 1
			|| strchr(Tcl_GetString(v), '(') != NULL
			|| NestIn(nf->initName, nf->ninit, v) >= 0
			|| NestIn(nf->initName, nf->ninit, l) >= 0
			|| NestIn(nf->inVar, nf->nin, v) >= 0) {
		    ok = 0;
		    TclTypeDecrIf(v);
		    TclTypeDecrIf(l);
		} else {
		    nf->inVar[nf->nin] = v;
		    nf->inList[nf->nin++] = l;
		    Tcl_IncrRefCount(v);
		    Tcl_IncrRefCount(l);
		}
	    }
	    if (ok) {
		nf->inner = NestLit(w[parse.numWords - 1]);
		if (nf->inner == NULL) {
		    ok = 0;
		} else {
		    Tcl_IncrRefCount(nf->inner);
		    phase = 1;
		}
	    }
	} else if (strcmp(Tcl_GetString(c0), "set") == 0
		&& parse.numWords == 2 && phase == 1) {
	    /* set s : le résultat */
	    Tcl_Obj *nm = NestLit(w[1]);

	    if (nm == NULL || NestIn(nf->initName, nf->ninit, nm) < 0) {
		ok = 0;
		TclTypeDecrIf(nm);
	    } else {
		nf->res = nm;
		Tcl_IncrRefCount(nm);
		phase = 2;
	    }
	} else {
	    ok = 0;
	}
	TclTypeDecrIf(c0);
	Tcl_FreeParse(&parse);
    }
    if (!ok || phase != 2) {
	VecNestFree(nf);
	return NULL;
    }
    /* le corps intérieur : vectorisable */
    {
	Tcl_Size il;
	const char *is = Tcl_GetStringFromObj(nf->inner, &il);

	if (!TclVecCompilable(interp, 0, is, il)) {
	    VecNestFree(nf);
	    return NULL;
	}
    }
    nf->ok = 1;
    return nf;
}

static void
VecNestFreeAny(void *p)
{
    VecNest *nf = (VecNest *) p;

    if (nf != NULL && nf->refs > 0) {
	nf->dead = 1;			/* (libérée à la fin de l'appel) */
	return;
    }
    VecNestFree(nf);
}

/* (pour la compilation : la forme seule) */
static int
VecNestForm(Tcl_Interp *interp, const char *body, Tcl_Size len)
{
    VecNest *nf = VecNestParse(interp, body, len);

    if (nf == NULL) {
	return 0;
    }
    VecNestFree(nf);
    return 1;
}

/* les doubles d'une liste (cases ou objets) dans out[0..m) ; 0 sinon */
static int
NestRow(Tcl_Obj *row, Tcl_Size m, int asIs, double *out)
{
    Tcl_Obj *c = TCL_ANNOT_CONTENT(row), **ev;
    const unsigned char *cd;
    Tcl_Size cl, k;
    size_t cs;
    int ck, cz;

    if (TclCompactScalarInfo(c, &cl, &cd, &cs, &ck, &cz)) {
	if (cl != m) {
	    return 0;
	}
	for (k = 0; k < m; k++) {
	    MNum v;

	    if (!TclTypeVecCellNum(cd + (size_t) k * cs, ck, cz, &v) || v.isD != 1) {
		return 0;
	    }
	    out[k] = v.d;
	}
	return 1;
    }
    if (Tcl_ListObjGetElements(NULL, row, &cl, &ev) != TCL_OK || cl != m) {
	return 0;
    }
    for (k = 0; k < m; k++) {
	MNum v;

	if (!TclTypeMNumOf(ev[k], &v) || v.isD != 1 || (asIs && !TclTypeMCanonText(ev[k]))) {
	    return 0;
	}
	out[k] = v.d;
    }
    return 1;
}

static int
VecNestRun(Tcl_Interp *interp, VecNest *nf, Tcl_Obj *outName,
	Tcl_Obj *listObj, const char **whyPtr, Tcl_Size *nPtr,
	const char **progPtr)
{
    VecScriptEntry *ce;
    const MProg *gp;
    Tcl_Obj **rows, *src[NEST_MAXV], *initVal[NEST_MAXV], *res;
    double *mat[NEST_MAXV], *dv = NULL, **dcol = NULL, *out = NULL;
    MNum *vars = NULL;
    int *dld = NULL, *slotIn = NULL, *slotInit = NULL, nld = 0, i, k;
    int resSlot = -1, rc = TCL_CONTINUE;
    Tcl_Size n, m = -1, e;
    VecDxWork w;
    int haveW = 0;

    memset(mat, 0, sizeof(mat));
    memset(src, 0, sizeof(src));
    ce = VecScriptGet(interp, nf->inner);
    if (ce->why != NULL || !ce->dxOK || ce->npaths > 0) {
	*whyPtr = "an inner body that is not a float computation";
	return TCL_CONTINUE;
    }
    gp = &ce->g;
    if (Tcl_ListObjGetElements(NULL, listObj, &n, &rows) != TCL_OK
	    || n == 0) {
	*whyPtr = "an outer list that is not a list";
	return TCL_CONTINUE;
    }
    if (NestIn(nf->initName, nf->ninit, outName) >= 0
	    || NestIn(nf->inVar, nf->nin, outName) >= 0) {
	*whyPtr = "an outer variable written inside";
	return TCL_CONTINUE;
    }
    /* les listes intérieures : une ligne de la liste extérieure, ou fixe */
    for (k = 0; k < nf->nin; k++) {
	Tcl_Size len;

	if (strcmp(Tcl_GetString(nf->inList[k]), Tcl_GetString(outName))
		== 0) {
	    src[k] = NULL;
	    if (Tcl_ListObjLength(NULL, rows[0], &len) != TCL_OK) {
		goto refuse;
	    }
	} else {
	    src[k] = Tcl_ObjGetVar2(interp, nf->inList[k], NULL, 0);
	    if (src[k] == NULL
		    || Tcl_ListObjLength(NULL, src[k], &len) != TCL_OK) {
		Tcl_ResetResult(interp);
		goto refuse;
	    }
	}
	if (m >= 0 && len != m) {
	    goto refuse;		/* (des listes de longueurs diverses) */
	}
	m = len;
    }
    if (m <= 0 || n * m < NEST_MIN) {
	*whyPtr = "short lists";
	return TCL_CONTINUE;
    }
    /* les variables : sans témoin */
    if (!TclTypeVecPlainVar(interp, outName)) {
	goto refuse;
    }
    for (k = 0; k < nf->nin; k++) {
	if (!TclTypeVecPlainVar(interp, nf->inVar[k])) {
	    goto refuse;
	}
    }
    for (k = 0; k < nf->ninit; k++) {
	if (!TclTypeVecPlainVar(interp, nf->initName[k])) {
	    goto refuse;
	}
	if (nf->initLit[k] != NULL) {
	    initVal[k] = nf->initLit[k];
	} else {
	    initVal[k] = Tcl_ObjGetVar2(interp, nf->initVar[k], NULL, 0);
	    if (initVal[k] == NULL) {
		Tcl_ResetResult(interp);
		goto refuse;
	    }
	}
    }
    /* les noms du corps intérieur */
    dv = (double *) Tcl_Alloc(sizeof(double) * (size_t) (gp->nnames
	    + ce->nh + 1));
    dcol = (double **) Tcl_Alloc(sizeof(double *) * (size_t) (gp->nnames
	    + 1));
    dld = (int *) Tcl_Alloc(sizeof(int) * (size_t) (gp->nnames + 1));
    vars = (MNum *) Tcl_Alloc(sizeof(MNum) * (size_t) (gp->nnames + 1));
    slotIn = (int *) Tcl_Alloc(sizeof(int) * (size_t) (gp->nnames + 1));
    slotInit = (int *) Tcl_Alloc(sizeof(int) * (size_t) (gp->nnames + 1));
    for (i = 0; i < gp->nnames; i++) {
	int a = NestIn(nf->inVar, nf->nin, gp->names[i]);
	int b = NestIn(nf->initName, nf->ninit, gp->names[i]);

	dcol[i] = NULL;
	dv[i] = 0.0;
	vars[i].isD = 1;
	vars[i].d = 0.0;
	slotIn[i] = a;
	slotInit[i] = b;
	if (ce->written[i] && b < 0) {
	    goto refuse;		/* (écrit, sans valeur de départ) */
	}
	if (a >= 0) {
	    dld[nld++] = i;
	} else if (b >= 0) {
	    MNum v;

	    if (!TclTypeMNumOf(TCL_ANNOT_CONTENT(initVal[b]), &v) || v.isD != 1
		    || (ce->asIs && !TclTypeMCanonText(initVal[b]))) {
		goto refuse;
	    }
	    vars[i] = v;
	} else if (strcmp(Tcl_GetString(gp->names[i]),
		Tcl_GetString(outName)) == 0) {
	    goto refuse;		/* (la ligne lue comme un nombre) */
	} else {
	    /* une valeur fixe */
	    Tcl_Obj *fv = Tcl_ObjGetVar2(interp, gp->names[i], NULL, 0);
	    MNum v;

	    if (fv == NULL) {
		Tcl_ResetResult(interp);
		if (ce->temp[i]) {
		    continue;
		}
		goto refuse;
	    }
	    if (!TclTypeMNumOf(TCL_ANNOT_CONTENT(fv), &v) || v.isD != 1
		    || (ce->asIs && !TclTypeMCanonText(fv))) {
		goto refuse;
	    }
	    vars[i] = v;
	    dv[i] = v.d;
	}
	if (strcmp(Tcl_GetString(gp->names[i]), Tcl_GetString(nf->res))
		== 0) {
	    resSlot = i;
	}
    }
    if (resSlot < 0 || !ce->written[resSlot]) {
	goto refuse;
    }
    /* les lignes et les listes fixes, en doubles, une fois */
    for (k = 0; k < nf->nin; k++) {
	int j = (src[k] == NULL) ? -1 : k;

	if (src[k] == NULL) {
	    /* une seule copie de la liste extérieure, même lue deux fois */
	    for (j = 0; j < k; j++) {
		if (src[j] == NULL) {
		    break;
		}
	    }
	    if (j < k) {
		mat[k] = NULL;
		continue;
	    }
	    mat[k] = (double *) Tcl_Alloc(sizeof(double) * (size_t) (n * m));
	    for (e = 0; e < n; e++) {
		if (!NestRow(rows[e], m, ce->asIs, mat[k] + e * m)) {
		    *whyPtr = "an element that is not a double";
		    goto done;
		}
	    }
	} else {
	    mat[k] = (double *) Tcl_Alloc(sizeof(double) * (size_t) m);
	    if (!NestRow(src[k], m, ce->asIs, mat[k])) {
		*whyPtr = "an element that is not a double";
		goto done;
	    }
	}
    }
    /* le pli, ligne par ligne */
    out = (double *) Tcl_Alloc(sizeof(double) * (size_t) n);
    VecDxWorkInit(&w, ce);
    haveW = 1;
    for (e = 0; e < n; e++) {
	for (i = 0; i < gp->nnames; i++) {
	    if (slotInit[i] >= 0) {
		dv[i] = vars[i].d;
	    } else if (slotIn[i] >= 0) {
		int a = slotIn[i], j;

		if (src[a] != NULL) {
		    dcol[i] = mat[a];
		} else {
		    for (j = 0; mat[j] == NULL || src[j] != NULL; j++) {
		    }
		    dcol[i] = mat[j] + e * m;
		}
	    }
	}
	if (!VecDxRun(ce, &w, m, dv, dcol, dld, nld, vars, progPtr)) {
	    *whyPtr = "an element errs (overflow, division by zero...)";
	    goto done;
	}
	out[e] = dv[resSlot];
    }
    /* les variables, comme après la boucle ordinaire */
    {
	Tcl_Obj *last = rows[n - 1], *o;

	if (Tcl_ObjSetVar2(interp, outName, NULL, last, TCL_LEAVE_ERR_MSG)
		== NULL) {
	    rc = TCL_ERROR;
	    goto done;
	}
	for (k = 0; k < nf->nin; k++) {
	    if (Tcl_ListObjIndex(NULL, src[k] != NULL ? src[k] : last, m - 1,
		    &o) != TCL_OK || o == NULL
		    || Tcl_ObjSetVar2(interp, nf->inVar[k], NULL, o,
		    TCL_LEAVE_ERR_MSG) == NULL) {
		rc = TCL_ERROR;
		goto done;
	    }
	}
	for (k = 0; k < nf->ninit; k++) {
	    int s2;

	    for (s2 = 0; s2 < gp->nnames; s2++) {
		if (slotInit[s2] == k && ce->written[s2]) {
		    break;
		}
	    }
	    o = (s2 < gp->nnames) ? Tcl_NewDoubleObj(dv[s2]) : initVal[k];
	    if (Tcl_ObjSetVar2(interp, nf->initName[k], NULL, o,
		    TCL_LEAVE_ERR_MSG) == NULL) {
		rc = TCL_ERROR;
		goto done;
	    }
	}
    }
    res = Tcl_NewListObj(0, NULL);
    for (e = 0; e < n; e++) {
	Tcl_ListObjAppendElement(NULL, res, Tcl_NewDoubleObj(out[e]));
    }
    Tcl_SetObjResult(interp, res);
    *nPtr = n * m;
    rc = TCL_OK;
    goto done;
  refuse:
    if (*whyPtr == NULL) {
	*whyPtr = "a variable that does not fit (traced, typed, missing, not a "
		"double...)";
    }
  done:
    if (haveW) {
	VecDxWorkFree(&w);
    }
    for (k = 0; k < NEST_MAXV; k++) {
	if (mat[k] != NULL) {
	    Tcl_Free(mat[k]);
	}
    }
    if (dv != NULL) {
	Tcl_Free(dv);
	Tcl_Free(dcol);
	Tcl_Free(dld);
	Tcl_Free(vars);
	Tcl_Free(slotIn);
	Tcl_Free(slotInit);
    }
    if (out != NULL) {
	Tcl_Free(out);
    }
    return rc;
}

static int
VecNestLoop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    VecSlot *sl;
    VecNest *nf;
    Tcl_Obj **vv, *outName;
    Tcl_Size nv;
    MapRep rep, *save;
    MapLog *l;
    const char *why = NULL, *prog = "float";
    Tcl_Size n = 0;
    int rc;

    if (!isLmap || objc != 4 || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || TclTypeVecEnv(VEC_ENV_NOVECLOOP) || TclTypeVecEnv(VEC_ENV_NONEST)) {
	return TCL_CONTINUE;
    }
    sl = TclTypeVecSlotOf(interp, objv[3]);
    if (sl == NULL) {
	return TCL_CONTINUE;
    }
    if (sl->nestKnown == 0) {
	Tcl_Size bl;
	const char *bs = Tcl_GetStringFromObj(objv[3], &bl);

	sl->nest = VecNestParse(interp, bs, bl);
	sl->nestKnown = 1;
    }
    nf = (VecNest *) sl->nest;
    if (nf == NULL || Tcl_ListObjGetElements(NULL, objv[1], &nv, &vv)
	    != TCL_OK || nv != 1) {
	return TCL_CONTINUE;
    }
    /* le nom copié : la liste des noms (un littéral) change de forme quand
     * le nom sert à chercher la variable, et libère ses éléments */
    outName = Tcl_NewStringObj(Tcl_GetString(vv[0]), -1);
    Tcl_IncrRefCount(outName);
    nf->refs++;
    l = TclTypeMapRepEnter(interp, &rep, &save, 0);
    rc = VecNestRun(interp, nf, outName, objv[2], &why, &n, &prog);
    TclTypeMapRepLeave(save);
    Tcl_DecrRefCount(outName);
    if (--nf->refs == 0 && nf->dead) {
	VecNestFree(nf);
    }
    if (l != NULL) {
	if (rc == TCL_OK) {
	    rep.pass = "nest";
	    rep.prog = prog;
	    rep.elements = n;
	    if (strcmp(prog, "blocks") == 0) {
		rep.blocks = n;
	    } else {
		rep.elementwise = n;
	    }
	    TclTypeMapLogAdd(interp, l, "lmap", &rep, NULL);
	} else if (rc == TCL_CONTINUE && why != NULL) {
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    TclTypeMapLogAdd(interp, l, "lmap", NULL, why);
	    Tcl_RestoreInterpState(interp, st);
	}
	TclTypeMapRepFree(&rep);
    }
    return rc;
}

/*
 * ::tcl::unsupported::storage VALUE (v18m) : comment le contenu est rangé,
 * pour comparer un profil de chemin à la lecture réelle. Lecture seule.
 */
int
TclTypeStorageObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *v = objv[1];
    TclType *tp = NULL;
    const char *s;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "value");
	return TCL_ERROR;
    }
    if (TclIsAnnotated(v)) {
	Tcl_Obj *c = NULL;

	if (TclAnnotInfo(v, &c, &tp, NULL, NULL) == 1 && c != NULL) {
	    v = c;
	}
    }
    if (TclIsCompactView(v)) {
	s = "cells view";
    } else if (TclIsCompactElem(v)) {
	s = "cells element";
    } else if (TclIsCompact(v)) {
	s = "cells";
    } else if (TclIsObjView(v)) {
	s = "objects view";
    } else if (TclHasInternalRep(v, &tclListType)) {
	s = "list";
    } else {
	s = "other";
    }
    Tcl_SetObjResult(interp, Tcl_NewStringObj(s, -1));
    return TCL_OK;
}

/* ::tcl::unsupported::scriptprofile SCRIPT (v18l) */
int
TclTypeScriptProfileObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *d;
    Tcl_Size len;
    const char *s;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "script");
	return TCL_ERROR;
    }
    s = Tcl_GetStringFromObj(objv[1], &len);
    TclScriptProfile(interp, s, len, &d);
    Tcl_SetObjResult(interp, d);
    return TCL_OK;
}

static int VecBodyForm(Tcl_Interp *interp, int isLmap, Tcl_Obj *body,
	Tcl_Obj **exprPtr, Tcl_Obj **foldPtr, int *assignPtr);

/* un nom de variable simple : lettres, chiffres, _ */
static int
VecPlainName(const char *p, Tcl_Size n)
{
    Tcl_Size i;

    if (n <= 0) {
	return 0;
    }
    for (i = 0; i < n; i++) {
	if (!(isalnum(UCHAR(p[i])) || p[i] == '_')) {
	    return 0;
	}
    }
    return 1;
}

/*
 * incr s ?E? (foreach) : E est 1, un entier écrit, $v, ou [expr {E}].
 * L'expression rendue : ($s + E) ; l'appelant vérifie que tout reste entier
 * (sinon la boucle ordinaire, qui donne l'erreur d'incr).
 */
static int
VecIncrForm(Tcl_Interp *interp, Tcl_Parse *pp, Tcl_Obj **exprPtr,
	Tcl_Obj **foldPtr)
{
    Tcl_Token *t0 = pp->tokenPtr, *t1, *t2;
    Tcl_Obj *w0, *w1 = NULL, *add = NULL;
    int braced, ok = 0;

    w0 = VecSimpleWord(t0, &braced);
    if (w0 == NULL || strcmp(Tcl_GetString(w0), "incr") != 0
	    || !VecBuiltin(interp, "incr", Tcl_IncrObjCmd)) {
	goto done;
    }
    t1 = t0 + 1 + t0->numComponents;
    w1 = VecSimpleWord(t1, &braced);
    if (w1 == NULL || braced || !VecPlainName(Tcl_GetString(w1),
	    (Tcl_Size) strlen(Tcl_GetString(w1)))) {
	goto done;
    }
    if (pp->numWords == 2) {
	add = Tcl_NewStringObj("1", 1);
    } else {
	Tcl_Obj *lit;
	Tcl_WideInt w;

	t2 = t1 + 1 + t1->numComponents;
	if ((lit = VecSimpleWord(t2, &braced)) != NULL) {
	    /* un entier écrit (décimal, sans espace) */
	    const char *q = Tcl_GetString(lit);
	    const char *r = (*q == '-' || *q == '+') ? q + 1 : q;

	    if (!braced && *r != '\0' && strspn(r, "0123456789")
		    == strlen(r) && (*r != '0' || r[1] == '\0')
		    && Tcl_GetWideIntFromObj(NULL, lit, &w) == TCL_OK) {
		add = Tcl_ObjPrintf("%" TCL_LL_MODIFIER "d", (long long) w);
	    }
	    TclDiscard(lit);
	} else if (t2->type == TCL_TOKEN_WORD && t2->numComponents == 2
		&& t2[1].type == TCL_TOKEN_VARIABLE
		&& t2[1].numComponents == 1 && t2[2].type == TCL_TOKEN_TEXT
		&& VecPlainName(t2[2].start, t2[2].size)) {
	    /* $v */
	    add = Tcl_NewStringObj(t2[1].start, t2[1].size);
	} else if (t2->type == TCL_TOKEN_WORD && t2->numComponents == 1
		&& t2[1].type == TCL_TOKEN_COMMAND) {
	    /* [expr {E}] */
	    Tcl_Obj *inner = Tcl_NewStringObj(t2[1].start + 1,
		    t2[1].size - 2), *ie = NULL, *dummy = NULL;
	    int da;

	    Tcl_IncrRefCount(inner);
	    if (VecBodyForm(interp, 1, inner, &ie, &dummy, &da) && ie != NULL
		    && Tcl_GetString(inner)[0] != '(') {
		add = ie;
	    } else if (ie != NULL) {
		TclDiscard(ie);
	    }
	    Tcl_DecrRefCount(inner);
	}
    }
    if (add != NULL) {
	*exprPtr = Tcl_ObjPrintf("($%s + %s)", Tcl_GetString(w1),
		Tcl_GetString(add));
	*foldPtr = w1;
	w1 = NULL;
	TclDiscard(add);
	ok = 1;
    }
  done:
    if (w1 != NULL) {
	TclDiscard(w1);
    }
    if (w0 != NULL) {
	TclDiscard(w0);
    }
    return ok;
}

/*
 * Le corps : (E), ou expr {E} (lmap) ; (s = E), ou set s [expr {E}]
 * (foreach). *exprPtr reçoit « (E) », *foldPtr le nom de s (foreach). 0 si
 * le corps n'a pas une de ces formes.
 */
static int
VecBodyForm(Tcl_Interp *interp, int isLmap, Tcl_Obj *body, Tcl_Obj **exprPtr,
	Tcl_Obj **foldPtr, int *assignPtr)
{
    Tcl_Size len;
    const char *b = Tcl_GetStringFromObj(body, &len), *e = b + len, *p;
    Tcl_Parse parse;
    int depth = 0, braced, ok = 0;

    *exprPtr = *foldPtr = NULL;
    *assignPtr = 0;
    while (b < e && isspace(UCHAR(*b))) {
	b++;
    }
    while (e > b && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (e - b >= 2 && *b == '(' && e[-1] == ')') {
	/* (E) ou (s = E) : la parenthèse ouvrante ferme à la fin, pas de ; */
	const char *in = b + 1, *ie = e - 1, *eq = NULL;

	for (p = b; p < e; p++) {
	    if (*p == '(' || *p == '[' || *p == '{') {
		depth++;
	    } else if (*p == ')' || *p == ']' || *p == '}') {
		if (--depth == 0 && p != e - 1) {
		    return 0;
		}
	    } else if (depth == 1 && (*p == ';' || *p == '"' || *p == '\\')) {
		return 0;
	    } else if (depth == 1 && *p == '=' && eq == NULL
		    && p[1] != '=' && p > in && p[-1] != '=' && p[-1] != '!'
		    && p[-1] != '<' && p[-1] != '>') {
		eq = p;
	    }
	}
	if (eq == NULL) {
	    if (!isLmap) {
		return 0;
	    }
	    *exprPtr = Tcl_NewStringObj(b, e - b);
	    return 1;
	}
	if (isLmap) {
	    return 0;
	}
	{
	    const char *n = in, *ne = eq;

	    while (n < ne && isspace(UCHAR(*n))) {
		n++;
	    }
	    while (ne > n && isspace(UCHAR(ne[-1]))) {
		ne--;
	    }
	    for (p = n; p < ne; p++) {
		if (!(isalnum(UCHAR(*p)) || *p == '_')) {
		    return 0;
		}
	    }
	    if (n == ne) {
		return 0;
	    }
	    *foldPtr = Tcl_NewStringObj(n, ne - n);
	    *exprPtr = Tcl_ObjPrintf("(%.*s)", (int) (ie - eq - 1), eq + 1);
	    *assignPtr = 1;		/* (s = E) : E tel qu'il est rendu */
	    return 1;
	}
    }
    /* expr {E} ; set s [expr {E}] */
    if (Tcl_ParseCommand(NULL, b, e - b, 0, &parse) != TCL_OK) {
	return 0;
    }
    if (parse.term < e - 1 || parse.commentSize > 0) {
	goto parsedone;		/* plus d'une commande */
    }
    if (isLmap && parse.numWords == 2) {
	Tcl_Obj *w0 = VecSimpleWord(parse.tokenPtr, &braced), *w1;

	if (w0 != NULL && strcmp(Tcl_GetString(w0), "expr") == 0
		&& VecBuiltin(interp, "expr", Tcl_ExprObjCmd)) {
	    Tcl_Token *t1 = parse.tokenPtr + 1 + parse.tokenPtr->numComponents;

	    w1 = VecSimpleWord(t1, &braced);
	    if (w1 != NULL && braced) {
		*exprPtr = Tcl_ObjPrintf("(%s)", Tcl_GetString(w1));
		ok = 1;
	    }
	    if (w1 != NULL) {
		TclDiscard(w1);
	    }
	}
	if (w0 != NULL) {
	    TclDiscard(w0);
	}
    } else if (!isLmap && (parse.numWords == 2 || parse.numWords == 3)
	    && VecIncrForm(interp, &parse, exprPtr, foldPtr)) {
	/* incr s ?E? : un cumul d'entiers, ($s + E) */
	*assignPtr = 2;
	ok = 1;
    } else if (!isLmap && parse.numWords == 3) {
	Tcl_Token *t0 = parse.tokenPtr, *t1, *t2;
	Tcl_Obj *w0 = VecSimpleWord(t0, &braced), *w1 = NULL;

	t1 = t0 + 1 + t0->numComponents;
	t2 = t1 + 1 + t1->numComponents;
	if (w0 != NULL && strcmp(Tcl_GetString(w0), "set") == 0
		&& VecBuiltin(interp, "set", Tcl_SetObjCmd)
		&& (w1 = VecSimpleWord(t1, &braced)) != NULL && !braced
		&& t2->type == TCL_TOKEN_WORD && t2->numComponents == 1
		&& t2[1].type == TCL_TOKEN_COMMAND) {
	    /* [expr {E}] : le script entre crochets, une commande */
	    Tcl_Obj *inner = Tcl_NewStringObj(t2[1].start + 1,
		    t2[1].size - 2);
	    Tcl_Obj *ie = NULL, *dummy = NULL;
	    int da;

	    Tcl_IncrRefCount(inner);
	    if (VecBodyForm(interp, 1, inner, &ie, &dummy, &da) && ie != NULL
		    && Tcl_GetString(inner)[0] != '(') {
		*exprPtr = ie;
		*foldPtr = w1;
		w1 = NULL;
		ok = 1;
	    } else if (ie != NULL) {
		TclDiscard(ie);
	    }
	    Tcl_DecrRefCount(inner);
	}
	if (w1 != NULL) {
	    TclDiscard(w1);
	}
	if (w0 != NULL) {
	    TclDiscard(w0);
	}
    }
  parsedone:
    Tcl_FreeParse(&parse);
    return ok;
}

/* une variable que la boucle peut poser sans témoin : pas d'élément de
 * tableau, pas un tableau, pas de trace, pas de type ni de contrat */
int
TclTypeVecPlainVar(Tcl_Interp *interp, Tcl_Obj *name)
{
    Var *varPtr, *arrayPtr = NULL;
    const char *n = Tcl_GetString(name);

    if (strchr(n, '(') != NULL || *n == '\0') {
	return 0;
    }
    varPtr = TclObjLookupVarEx(interp, name, NULL, 0, NULL, 0, 0, &arrayPtr);
    if (varPtr == NULL) {
	return 1;			/* (pas encore là : créée sans trace) */
    }
    if (TclIsVarArray(varPtr) || TclIsVarTraced(varPtr)
	    || (arrayPtr != NULL && TclIsVarTraced(arrayPtr))
	    || (varPtr->flags & (VAR_TYPED | VAR_CONTRACT))) {
	return 0;
    }
    return 1;
}

/*
 * v18k : un accumulateur typé d'un scalaire numérique simple ({double}s,
 * {int}s, un nominal sur eux comme {mm}s : ni prédicat, ni représentation
 * binaire, ni bornes, ni famille). Le cumul se fait en nombres nus ; seule
 * la dernière valeur s'écrit, par le contrat. Une valeur intermédiaire ne
 * peut pas le violer sans que la dernière le viole aussi (pas de
 * prédicat) ; si la dernière échoue, la boucle ordinaire reprend depuis le
 * début et donne l'erreur à sa place.
 */
static int
VecNumericContract(Tcl_Interp *interp, Tcl_Obj *name)
{
    Var *varPtr, *arrayPtr = NULL;
    const char *n = Tcl_GetString(name);
    TclType *tp;

    if (strchr(n, '(') != NULL || *n == '\0') {
	return 0;
    }
    varPtr = TclObjLookupVarEx(interp, name, NULL, 0, NULL, 0, 0, &arrayPtr);
    if (varPtr == NULL || TclIsVarArray(varPtr) || TclIsVarTraced(varPtr)
	    || arrayPtr != NULL
	    || !(varPtr->flags & (VAR_TYPED | VAR_CONTRACT))) {
	return 0;
    }
    tp = TclVarRefType(interp, n);
    Tcl_ResetResult(interp);
    /* v18m : la règle unique, celle du profil du type (comme l'écriture
     * sur place de tclTypedVar.c) */
    return tp != NULL && (TclTypeProfileOf(tp)->flags & TCLTP_NUMERIC);
}

/* v18m : la voie simple (type map) est rentable dès 8 éléments, son coût
 * fixe réduit (programme gardé, copies gardées, tableaux sur la pile) */
#define VEC_MIN_SIMPLE 8

/* un entier (grand ou non), au sens d'incr */
static int
VecIsInt(Tcl_Obj *o)
{
    void *p;
    int t;

    if (Tcl_GetNumberFromObj(NULL, o, &p, &t) != TCL_OK) {
	return 0;
    }
    return t == TCL_NUMBER_INT || t == TCL_NUMBER_BIG;
}

static int VecTypeMapRun(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[], const char **whyPtr);

/*
 * Les listes de variables, copiées : le mot peut être l'objet-nom d'une
 * variable locale compilée (un littéral partagé), dont la recherche de
 * variable efface la représentation interne (tclVar.c, [80304238ac]) ;
 * ses éléments de liste disparaîtraient sous nos pieds.
 */
static int
VecTypeMap(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *small[16], **ov = (objc <= 16) ? small
	    : (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) objc);
    Tcl_Size k;
    int rc;

    MapRep rep, *save;
    MapLog *l;
    const char *why = NULL;

    if (!tclTypeMapLogAny && objc >= 4) {
	/* v18m : trop court pour la voie simple, sans relevé à faire : rien
	 * à copier */
	Tcl_Size len, nl = 0;

	for (k = 2; k < objc - 1; k += 2) {
	    if (Tcl_ListObjLength(NULL, objv[k], &len) == TCL_OK
		    && len > nl) {
		nl = len;
	    }
	}
	if (nl < VEC_MIN_SIMPLE) {
	    if (ov != small) {
		Tcl_Free(ov);
	    }
	    return TCL_CONTINUE;
	}
    }
    {
	/* les listes de noms copiées (à l'abri d'un changement de
	 * représentation du littéral) ; v18m : la copie gardée dans la case
	 * du corps, reprise tant que le texte est le même */
	VecSlot *sl = (objc >= 2) ? TclTypeVecSlotOf(interp, objv[objc - 1]) : NULL;

	for (k = 0; k < objc; k++) {
	    if (k % 2 == 1 && k < objc - 1) {
		Tcl_Obj **cp = (sl != NULL && k / 2 < 4) ? &sl->vdup[k / 2]
			: NULL;
		Tcl_Size l1, l2;
		const char *t1, *t2;

		if (cp != NULL && *cp != NULL) {
		    t1 = Tcl_GetStringFromObj(objv[k], &l1);
		    t2 = Tcl_GetStringFromObj(*cp, &l2);
		    if (l1 == l2 && memcmp(t1, t2, (size_t) l1) == 0) {
			ov[k] = *cp;
			Tcl_IncrRefCount(ov[k]);
			continue;
		    }
		}
		ov[k] = Tcl_DuplicateObj(objv[k]);
		if (cp != NULL) {
		    if (*cp != NULL) {
			Tcl_DecrRefCount(*cp);
		    }
		    *cp = ov[k];
		    Tcl_IncrRefCount(*cp);
		}
	    } else {
		ov[k] = objv[k];
	    }
	    Tcl_IncrRefCount(ov[k]);
	}
    }
    l = TclTypeMapRepEnter(interp, &rep, &save, 0);
    rc = VecTypeMapRun(interp, isLmap, objc, ov, &why);
    TclTypeMapRepLeave(save);
    if (l != NULL) {
	/* v17y : le relevé global (une boucle candidate seulement) */
	if (rc == TCL_OK || rc == TCL_ERROR) {
	    TclTypeMapLogAdd(interp, l, isLmap ? "lmap" : "foreach", &rep, NULL);
	} else if (why != NULL) {
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    TclTypeMapLogAdd(interp, l, isLmap ? "lmap" : "foreach", NULL, why);
	    Tcl_RestoreInterpState(interp, st);
	}
	TclTypeMapRepFree(&rep);
    }
    for (k = 0; k < objc; k++) {
	Tcl_DecrRefCount(ov[k]);
    }
    if (ov != small) {
	Tcl_Free(ov);
    }
    return rc;
}

static int
VecTypeMapRun(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[], const char **whyPtr)
{
    Tcl_Obj *ex = NULL, *fv = NULL, **av = NULL, *init = NULL;
    Tcl_Size k, n = -1, len, ac = 0;
    int rc = TCL_CONTINUE, assign = 0, fresh = 0, pure = 0, pureKnown = 0;

    if (TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || TclTypeVecEnv(VEC_ENV_NOVECLOOP) || objc < 4
	    || (objc % 2) != 0) {
	return TCL_CONTINUE;
    }
    {
	/* v18m : le verdict de VecBodyForm, gardé dans la case du corps (le
	 * corps n'est plus relu à chaque appel) */
	VecSlot *sl = TclTypeVecSlotOf(interp, objv[objc - 1]);
	int li = isLmap ? 1 : 0;

	if (sl->form[li] == 2) {
	    return TCL_CONTINUE;
	}
	if (sl->form[li] == 1) {
	    ex = sl->fex[li];
	    fv = sl->ffv[li];
	    assign = sl->fassign[li];
	    pureKnown = 1;
	    pure = sl->fpure[li];
	    fresh = sl->ffresh[li];
	} else if (!VecBodyForm(interp, isLmap, objv[objc - 1], &ex, &fv,
		&assign)) {
	    if (ex != NULL) {
		TclDiscard(ex);
	    }
	    if (fv != NULL) {
		TclDiscard(fv);
	    }
	    /* (la case peut avoir été remise à neuf par un autre corps) */
	    sl = TclTypeVecSlotOf(interp, objv[objc - 1]);
	    sl->form[li] = 2;
	    return TCL_CONTINUE;
	} else {
	    sl = TclTypeVecSlotOf(interp, objv[objc - 1]);
	    sl->form[li] = 1;
	    sl->fex[li] = ex;
	    Tcl_IncrRefCount(ex);
	    sl->ffv[li] = fv;
	    if (fv != NULL) {
		Tcl_IncrRefCount(fv);
	    }
	    sl->fassign[li] = assign;
	    pure = MapExprPure(Tcl_GetString(ex), &fresh);
	    pureKnown = 1;
	    sl->fpure[li] = pure;
	    sl->ffresh[li] = fresh;
	}
    }
    Tcl_IncrRefCount(ex);
    if (fv != NULL) {
	Tcl_IncrRefCount(fv);
    }
    if (!(pureKnown ? pure : MapExprPure(Tcl_GetString(ex), &fresh))) {
	*whyPtr = "the expression is not in the vectorizable subset";
	goto decline;
    }
    if (assign == 1 && !fresh) {
	/* (s = E) garde un opérande tel quel ($u, ?:...), sans le
	 * normaliser comme expr : la boucle ordinaire */
	*whyPtr = "(s = E) where E may be an operand as is";
	goto decline;
    }
    /* une variable par liste, des listes de même longueur, assez longues */
    for (k = 1; k < objc - 1; k += 2) {
	Tcl_Obj **vv;
	Tcl_Size nv;

	if (Tcl_ListObjGetElements(NULL, objv[k], &nv, &vv) != TCL_OK
		|| nv != 1 || !TclTypeVecPlainVar(interp, vv[0])
		|| (fv != NULL && strcmp(Tcl_GetString(vv[0]),
		    Tcl_GetString(fv)) == 0)
		|| Tcl_ListObjLength(NULL, objv[k + 1], &len) != TCL_OK
		|| (n >= 0 && len != n)) {
	    *whyPtr = "one simple variable per list, lists of one length";
	    goto decline;
	}
	n = len;
    }
    if (n < VEC_MIN_SIMPLE) {
	*whyPtr = "short lists";
	goto decline;
    }
    if (fv != NULL) {
	/* le cumul : s doit exister (sa valeur de départ), sans témoin ;
	 * v18k : ou typé d'un scalaire numérique simple (VecNumericContract) */
	int typedAcc = 0;

	if (!TclTypeVecPlainVar(interp, fv)
		&& !(typedAcc = VecNumericContract(interp, fv))) {
	    *whyPtr = "the accumulator is traced, or typed beyond a plain "
		    "number";
	    goto decline;
	}
	if ((init = Tcl_ObjGetVar2(interp, fv, NULL, 0)) == NULL) {
	    *whyPtr = "the accumulator does not exist (or is traced)";
	    goto decline;
	}
	if (typedAcc && TclIsAnnotated(init)) {
	    /* le cumul part du nombre nu ; la fin s'écrit par le contrat */
	    init = TCL_ANNOT_CONTENT(init);
	}
	Tcl_IncrRefCount(init);
	if (assign == 2 && !VecIsInt(init)) {
	    *whyPtr = "incr: the accumulator is not an integer";
	    goto decline;		/* incr : s entier au départ */
	}
    }
    /* type map ?-fold {s init}? {v} L ... (E) */
    av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) (objc + 4));
    av[ac++] = objv[0];
    av[ac++] = objv[0];
    for (k = 1; k < objc - 1; k++) {
	av[ac++] = objv[k];
    }
    av[ac++] = ex;
    if (fv != NULL) {
	MapFold f;

	f.name = fv;
	f.init = init;
	rc = TclTypeMapList(interp, ac, av, &f);
    } else {
	rc = TclTypeMapList(interp, ac, av, NULL);
    }
    if (rc == TCL_OK && assign == 2) {
	/* incr : un cumul resté entier, sinon la boucle ordinaire (l'erreur
	 * d'incr sur l'élément qui n'est pas entier) */
	Tcl_Obj *fin = Tcl_ObjGetVar2(interp, fv, NULL, 0);

	if (fin == NULL || !VecIsInt(fin)) {
	    rc = TCL_ERROR;
	}
    }
    if (rc != TCL_OK) {
	/* l'erreur telle que la boucle la donne : la boucle ordinaire,
	 * depuis le début (le corps est pur ; s remis à son départ) */
	if (fv != NULL) {
	    Tcl_ObjSetVar2(interp, fv, NULL, init, 0);
	}
	Tcl_ResetResult(interp);
	rc = TCL_CONTINUE;
	*whyPtr = "an element errs: the ordinary loop, from the start";
    } else if (isLmap) {
	/* la liste des résultats, sans annotation (comme lmap) */
	Tcl_Obj *r = Tcl_GetObjResult(interp), *c = NULL;

	if (TclAnnotInfo(r, &c, NULL, NULL, NULL) != 0 && c != NULL) {
	    Tcl_SetObjResult(interp, c);
	}
    } else {
	Tcl_ResetResult(interp);	/* foreach ne rend rien */
    }
    Tcl_Free(av);
  decline:
    if (init != NULL) {
	Tcl_DecrRefCount(init);
    }
    if (fv != NULL) {
	Tcl_DecrRefCount(fv);
    }
    Tcl_DecrRefCount(ex);
    return rc;
}

/*
 * Le niveau compilation (v17s). TclVecCompilable : le corps a-t-il une
 * forme que le registre peut prendre ? (À la compilation : seules ces
 * boucles paient l'essai.) Le reste se décide à l'exécution, par
 * ::tcl::unsupported::vecloop isLmap v1 L1 ?v2 L2 ...? body, qui rend
 * {1 résultat} si la boucle a été faite, ou {0 L1 L2 ...} : les listes,
 * déjà évaluées, pour la boucle ordinaire.
 */
int
TclVecCompilable(Tcl_Interp *interp, int isLmap, const char *body,
	Tcl_Size len)
{
    Tcl_Obj *b = Tcl_NewStringObj(body, len), *ex = NULL, *fv = NULL;
    int assign = 0, fresh = 0, ok;

    Tcl_IncrRefCount(b);
    ok = VecBodyForm(interp, isLmap, b, &ex, &fv, &assign);
    if (ok) {
	Tcl_IncrRefCount(ex);
	ok = MapExprPure(Tcl_GetString(ex), &fresh)
		&& !(assign == 1 && !fresh);
	Tcl_DecrRefCount(ex);
    }
    if (!ok && isLmap) {
	/* v18m : un lmap dont le corps est un pli imbriqué */
	ok = VecNestForm(interp, body, len);
    }
    if (!ok && isLmap) {
	/* v18m : un lmap dont le corps appelle une procédure typée */
	ok = TclTypeVecPCallForm(interp, body, len);
    }
    if (!ok) {
	/* v18n : un lmap dont le corps est un graphe qui appelle une
	 * procédure typée, un foreach et ses plis */
	ok = TclTypeVecGraphForm(interp, body, len, isLmap);
    }
    if (!ok && !isLmap) {
	/* v18l : un corps pur au sens du profil des commandes */
	Tcl_Obj *d = NULL, *pure, *col;
	int pb = 0;

	TclScriptProfile(interp, body, len, &d);
	Tcl_IncrRefCount(d);
	pure = VecDictList(d, "pure");
	col = VecDictList(d, "collects");
	ok = pure != NULL && Tcl_GetBooleanFromObj(NULL, pure, &pb) == TCL_OK
		&& pb && (col == NULL || VecListLen(col) == 0);
	Tcl_DecrRefCount(d);
    }
    if (fv != NULL) {
	TclDiscard(fv);
    }
    Tcl_DecrRefCount(b);
    return ok;
}

/*
 * v18m : la boucle for comptée. for {...} {$i OP B} {incr i ?K?} corps,
 * OP l'un de < <= > >=, B un entier écrit, $n ou [llength $L], K un entier
 * écrit (du signe qui fait avancer la boucle), le corps vectorisable et
 * n'écrivant ni i, ni n, ni L : c'est foreach i [lseq ...] corps, puis
 * i = la première valeur qui ne passe plus le test. La compilation de for
 * (tclCompCmds.c, TclVecForCompilable) fait d'abord, après le départ,
 * ::tcl::unsupported::vecfor TEST NEXT CORPS : 1 si la boucle est faite,
 * 0 sinon (la boucle ordinaire suit, rien n'a été fait).
 */
#define VEC_FOR_MIN 28		/* for compté : en dessous, la boucle
				 * ordinaire (le coût de vecfor compris) */
#define VEC_FOR_MIN_INDEX 12	/* ... un corps qui lit par indice */

typedef struct VecForForm {
    char var[64];
    int op;			/* 0 <, 1 <=, 2 >, 3 >= */
    int bkind;			/* 0 entier écrit, 1 $n, 2 [llength $L] */
    Tcl_WideInt blit, step;
    char bvar[64];
} VecForForm;

static const char *
VfSpace(const char *p, const char *e)
{
    while (p < e && isspace(UCHAR(*p))) {
	p++;
    }
    return p;
}

static const char *
VfName(const char *p, const char *e, char *out)
{
    const char *q = p;

    while (q < e && (isalnum(UCHAR(*q)) || *q == '_')) {
	q++;
    }
    if (q == p || q - p >= 64) {
	return NULL;
    }
    memcpy(out, p, (size_t) (q - p));
    out[q - p] = '\0';
    return q;
}

static const char *
VfInt(const char *p, const char *e, Tcl_WideInt *out)
{
    const char *q = p;
    Tcl_WideUInt v = 0;
    int neg = 0;

    if (q < e && (*q == '-' || *q == '+')) {
	neg = (*q == '-');
	q++;
    }
    if (q >= e || !isdigit(UCHAR(*q)) || (*q == '0' && q + 1 < e
	    && isdigit(UCHAR(q[1])))) {
	return NULL;			/* (pas de zéro de tête : octal ?) */
    }
    while (q < e && isdigit(UCHAR(*q))) {
	if (v > ((Tcl_WideUInt) WIDE_MAX - 9) / 10) {
	    return NULL;
	}
	v = v * 10 + (Tcl_WideUInt) (*q++ - '0');
    }
    *out = neg ? -(Tcl_WideInt) v : (Tcl_WideInt) v;
    return q;
}

static int
VecForParse(const char *t, Tcl_Size tl, const char *n, Tcl_Size nl,
	VecForForm *f)
{
    const char *p = t, *e = t + tl;
    char v2[64];

    memset(f, 0, sizeof(*f));
    p = VfSpace(p, e);
    if (p >= e || *p++ != '$' || (p = VfName(p, e, f->var)) == NULL) {
	return 0;
    }
    p = VfSpace(p, e);
    if (p + 1 < e && p[0] == '<' && p[1] == '=') {
	f->op = 1, p += 2;
    } else if (p < e && p[0] == '<') {
	f->op = 0, p += 1;
    } else if (p + 1 < e && p[0] == '>' && p[1] == '=') {
	f->op = 3, p += 2;
    } else if (p < e && p[0] == '>') {
	f->op = 2, p += 1;
    } else {
	return 0;
    }
    p = VfSpace(p, e);
    if (p < e && *p == '$') {
	if ((p = VfName(p + 1, e, f->bvar)) == NULL) {
	    return 0;
	}
	f->bkind = 1;
    } else if (p < e && *p == '[') {
	p = VfSpace(p + 1, e);
	if (e - p < 7 || strncmp(p, "llength", 7) != 0) {
	    return 0;
	}
	p = VfSpace(p + 7, e);
	if (p >= e || *p != '$' || (p = VfName(p + 1, e, f->bvar)) == NULL) {
	    return 0;
	}
	p = VfSpace(p, e);
	if (p >= e || *p++ != ']') {
	    return 0;
	}
	f->bkind = 2;
    } else if ((p = VfInt(p, e, &f->blit)) == NULL) {
	return 0;
    }
    if (VfSpace(p, e) != e) {
	return 0;
    }
    /* incr i ?K?, ou (TIP 759) (i = $i + K), (i = $i - K), (i = K + $i) */
    p = VfSpace(n, n + nl);
    e = n + nl;
    f->step = 1;
    if (p < e && *p == '(') {
	const char *z = e;
	Tcl_WideInt k;

	while (z > p && isspace(UCHAR(z[-1]))) {
	    z--;
	}
	if (z - p < 2 || z[-1] != ')') {
	    return 0;
	}
	e = z - 1;
	p = VfSpace(p + 1, e);
	if ((p = VfName(p, e, v2)) == NULL || strcmp(v2, f->var) != 0) {
	    return 0;
	}
	p = VfSpace(p, e);
	if (p >= e || *p++ != '=' || (p < e && *p == '=')) {
	    return 0;
	}
	p = VfSpace(p, e);
	if (p < e && *p == '$') {
	    int sign;

	    if ((p = VfName(p + 1, e, v2)) == NULL
		    || strcmp(v2, f->var) != 0) {
		return 0;
	    }
	    p = VfSpace(p, e);
	    if (p >= e || (*p != '+' && *p != '-')) {
		return 0;
	    }
	    sign = (*p++ == '-') ? -1 : 1;
	    p = VfSpace(p, e);
	    if (p >= e || !isdigit(UCHAR(*p))
		    || (p = VfInt(p, e, &k)) == NULL) {
		return 0;
	    }
	    f->step = sign * k;
	} else {
	    if ((p = VfInt(p, e, &k)) == NULL) {
		return 0;
	    }
	    p = VfSpace(p, e);
	    if (p >= e || *p++ != '+') {
		return 0;
	    }
	    p = VfSpace(p, e);
	    if (p >= e || *p != '$' || (p = VfName(p + 1, e, v2)) == NULL
		    || strcmp(v2, f->var) != 0) {
		return 0;
	    }
	    f->step = k;
	}
    } else {
	if (e - p < 4 || strncmp(p, "incr", 4) != 0 || p + 4 >= e
		|| !isspace(UCHAR(p[4]))) {
	    return 0;
	}
	p = VfSpace(p + 4, e);
	if ((p = VfName(p, e, v2)) == NULL || strcmp(v2, f->var) != 0) {
	    return 0;
	}
	p = VfSpace(p, e);
	if (p < e && (p = VfInt(p, e, &f->step)) == NULL) {
	    return 0;
	}
    }
    if (VfSpace(p, e) != e || f->step == 0 || f->step == WIDE_MIN
	    || ((f->op <= 1) != (f->step > 0))) {
	return 0;
    }
    if (f->bkind != 0 && strcmp(f->bvar, f->var) == 0) {
	return 0;
    }
    return 1;
}

int
TclVecForCompilable(Tcl_Interp *interp, const char *start, Tcl_Size sl,
	const char *test, Tcl_Size tl,
	const char *next, Tcl_Size nl, const char *body, Tcl_Size bl,
	Tcl_Obj **varPtr, Tcl_Obj **boundPtr)
{
    VecForForm f;
    Tcl_Obj *d = NULL, *writes;
    Tcl_Size k, n;
    int ok;

    if (!VecForParse(test, tl, next, nl, &f)) {
	return 0;
    }
    if (f.bkind == 0) {
	/* départ {set i ENTIER} et borne écrite : le nombre de tours est
	 * connu ; trop peu, pas d'essai du tout */
	const char *p = VfSpace(start, start + sl), *e = start + sl;
	char v2[64];
	Tcl_WideInt a;

	int known = 0;

	if (e - p > 4 && strncmp(p, "set", 3) == 0 && isspace(UCHAR(p[3]))
		&& (p = VfName(VfSpace(p + 3, e), e, v2)) != NULL
		&& strcmp(v2, f.var) == 0
		&& (p = VfInt(VfSpace(p, e), e, &a)) != NULL
		&& VfSpace(p, e) == e) {
	    known = 1;
	} else if ((p = VfSpace(start, e)) < e && *p == '(') {
	    /* TIP 759 : (i = ENTIER) (p repart du début : la première
	     * lecture a pu le laisser à NULL) */
	    const char *z = e;

	    while (z > p && isspace(UCHAR(z[-1]))) {
		z--;
	    }
	    if (z[-1] == ')' && (p = VfName(VfSpace(p + 1, z - 1), z - 1,
		    v2)) != NULL && strcmp(v2, f.var) == 0
		    && (p = VfSpace(p, z - 1)) < z - 1 && *p == '='
		    && (p = VfInt(VfSpace(p + 1, z - 1), z - 1, &a)) != NULL
		    && VfSpace(p, z - 1) == z - 1) {
		known = 1;
	    }
	}
	if (known) {
	    Tcl_WideInt b = f.blit, span = (f.op <= 1) ? b - a : a - b;
	    Tcl_WideInt s = (f.step > 0) ? f.step : -f.step;

	    if ((f.op <= 1 ? (a > b) : (a < b)) || span / s + 1
		    < VEC_FOR_MIN_INDEX) {
		return 0;
	    }
	}
    }
    if (!TclVecCompilable(interp, 0, body, bl)) {
	return 0;
    }
    /* le corps n'écrit ni la variable de boucle ni la borne */
    TclScriptProfile(interp, body, bl, &d);
    Tcl_IncrRefCount(d);
    writes = VecDictList(d, "writes");
    ok = (writes != NULL
	    && Tcl_ListObjLength(NULL, writes, &n) == TCL_OK);
    for (k = 0; ok && k < n; k++) {
	Tcl_Obj *w;
	const char *ws;

	Tcl_ListObjIndex(NULL, writes, k, &w);
	ws = Tcl_GetString(w);
	if (strcmp(ws, f.var) == 0 || (f.bkind != 0
		&& strcmp(ws, f.bvar) == 0)) {
	    ok = 0;
	}
    }
    Tcl_DecrRefCount(d);
    if (ok) {
	/* les noms, passés en littéraux à vecfor (leur recherche se garde
	 * dans l'objet du nom) */
	*varPtr = Tcl_NewStringObj(f.var, -1);
	*boundPtr = Tcl_NewStringObj(f.bkind != 0 ? f.bvar : "", -1);
    }
    return ok;
}

typedef struct VecForEnt {
    Tcl_Obj *t, *n;		/* sans référence : vérifiés par le texte */
    Tcl_Size tl, nl;
    char tt[64], nt[64];
    VecForForm f;
} VecForEnt;

typedef struct VecForCache {
    VecForEnt e[8];
} VecForCache;

static Tcl_ThreadDataKey vecForKey;

static VecForCache *
VecForCacheGet(void)
{
    return (VecForCache *) Tcl_GetThreadData(&vecForKey,
	    sizeof(VecForCache));
}

/* ::tcl::unsupported::vecfor TEST NEXT BODY VAR BOUNDVAR : 1 (la boucle est
 * faite, la variable vaut sa valeur de sortie) ou 0 (rien n'est fait) */
int
TclTypeVecForObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    VecForForm f;
    Tcl_Size tl, nl;
    const char *t, *nx;
    Tcl_Obj *vo, *av[4], *lo, *so, *sto, *no;
    Tcl_WideInt a, b, k, fin;
    Tcl_WideUInt diff, s, n;
    int rc;

    if (objc != 6) {
	Tcl_WrongNumArgs(interp, 1, objv, "test next body var boundVar");
	return TCL_ERROR;
    }
    if (TclTypeOpsMode() == TCL_TYPE_OPS_OFF || TclTypeVecEnv(VEC_ENV_NOVECLOOP)
	    || Tcl_LimitTypeEnabled(interp, TCL_LIMIT_COMMANDS)
	    || Tcl_LimitTypeEnabled(interp, TCL_LIMIT_TIME)) {
	/* (une limite de commandes ou de temps : la boucle ordinaire, qui
	 * les compte et les vérifie à chaque tour) */
	goto no;
    }
    t = Tcl_GetStringFromObj(objv[1], &tl);
    nx = Tcl_GetStringFromObj(objv[2], &nl);
    {
	/* la forme lue gardée (8 cases par fil, par adresse des littéraux,
	 * vérifiées par le texte) */
	VecForCache *c = VecForCacheGet();
	VecForEnt *en = &c->e[((uintptr_t) objv[1] >> 4) % 8];

	if (en->t == objv[1] && en->n == objv[2] && en->tl == tl
		&& en->nl == nl && tl < 64 && nl < 64
		&& memcmp(en->tt, t, (size_t) tl) == 0
		&& memcmp(en->nt, nx, (size_t) nl) == 0) {
	    f = en->f;
	} else {
	    if (!VecForParse(t, tl, nx, nl, &f)) {
		goto no;
	    }
	    if (tl < 64 && nl < 64) {
		en->t = objv[1];
		en->n = objv[2];
		en->tl = tl;
		en->nl = nl;
		memcpy(en->tt, t, (size_t) tl);
		memcpy(en->nt, nx, (size_t) nl);
		en->f = f;
	    }
	}
    }
    vo = Tcl_ObjGetVar2(interp, objv[4], NULL, 0);
    if (vo == NULL || TclGetWideIntFromObj(NULL, vo, &a) != TCL_OK) {
	goto no;
    }
    if (f.bkind == 0) {
	b = f.blit;
    } else {
	Tcl_Obj *bo = Tcl_ObjGetVar2(interp, objv[5], NULL, 0);
	Tcl_Size len;

	if (bo == NULL) {
	    goto no;
	}
	if (f.bkind == 1) {
	    if (TclGetWideIntFromObj(NULL, bo, &b) != TCL_OK) {
		goto no;
	    }
	} else {
	    if (Tcl_ListObjLength(NULL, bo, &len) != TCL_OK) {
		goto no;
	    }
	    b = (Tcl_WideInt) len;
	}
    }
    k = f.step;
    s = (k > 0) ? (Tcl_WideUInt) k : (Tcl_WideUInt) (-k);
    switch (f.op) {
    case 0:
	if (a >= b) goto no;
	diff = (Tcl_WideUInt) b - (Tcl_WideUInt) a;
	n = diff / s + (diff % s != 0);
	break;
    case 1:
	if (a > b) goto no;
	diff = (Tcl_WideUInt) b - (Tcl_WideUInt) a;
	n = diff / s + 1;
	break;
    case 2:
	if (a <= b) goto no;
	diff = (Tcl_WideUInt) a - (Tcl_WideUInt) b;
	n = diff / s + (diff % s != 0);
	break;
    default:
	if (a < b) goto no;
	diff = (Tcl_WideUInt) a - (Tcl_WideUInt) b;
	n = diff / s + 1;
	break;
    }
    /* assez de tours (mesuré, en comptant le coût de vecfor : 12 pour un
     * corps flottant qui lit par indice, 28 sinon), et la valeur de sortie
     * a + n k
     * sans dépassement */
    if (n < VEC_FOR_MIN_INDEX) {
	goto no;
    }
    if (n < VEC_FOR_MIN) {
	VecScriptEntry *ce = VecScriptGet(interp, objv[3]);

	if (!(ce->why == NULL && ce->npaths > 0 && ce->dxOK)) {
	    goto no;
	}
    }
    if (n > (Tcl_WideUInt) 1 << 40
	    || n > (Tcl_WideUInt) WIDE_MAX / s) {
	goto no;
    }
    if (k > 0 ? (a > WIDE_MAX - (Tcl_WideInt) (n * s))
	    : (a < WIDE_MIN + (Tcl_WideInt) (n * s))) {
	goto no;
    }
    fin = (k > 0) ? a + (Tcl_WideInt) (n * s) : a - (Tcl_WideInt) (n * s);
    so = Tcl_NewWideIntObj(a);
    sto = Tcl_NewWideIntObj(k);
    no = Tcl_NewWideIntObj((Tcl_WideInt) n);
    Tcl_IncrRefCount(so);
    Tcl_IncrRefCount(sto);
    Tcl_IncrRefCount(no);
    lo = TclNewArithSeriesObj(NULL, 0, so, NULL, sto, no);
    Tcl_DecrRefCount(so);
    Tcl_DecrRefCount(sto);
    Tcl_DecrRefCount(no);
    if (lo == NULL) {
	goto no;
    }
    av[0] = Tcl_NewStringObj("foreach", 7);
    av[1] = objv[4];
    av[2] = lo;
    av[3] = objv[3];
    Tcl_IncrRefCount(av[0]);
    Tcl_IncrRefCount(av[2]);
    rc = TclVecEachloop(interp, 0, 4, av);
    Tcl_DecrRefCount(av[0]);
    Tcl_DecrRefCount(av[2]);
    if (rc == TCL_ERROR) {
	return TCL_ERROR;
    }
    if (rc != TCL_OK) {
	goto no;
    }
    if (Tcl_ObjSetVar2(interp, objv[4], NULL, Tcl_NewWideIntObj(fin),
	    TCL_LEAVE_ERR_MSG) == NULL) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(1));
    return TCL_OK;
  no:
    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(0));
    return TCL_OK;
}

int
TclTypeVecLoopObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    int isLmap, rc;
    Tcl_Size k, nl = 0;
    Tcl_Obj **av, *r;

    if (objc < 5 || (objc % 2) != 1
	    || Tcl_GetBooleanFromObj(interp, objv[1], &isLmap) != TCL_OK) {
	Tcl_WrongNumArgs(interp, 1, objv, "isLmap varList list "
		"?varList list ...? body");
	return TCL_ERROR;
    }
    /* d'abord le moins cher : assez d'éléments ? (v18m : le plus petit des
     * seuils ; chaque voie a le sien, VEC_MIN_SIMPLE, VEC_MIN_INDEX...) */
    for (k = 3; k < objc - 1; k += 2) {
	Tcl_Size len;

	if (Tcl_ListObjLength(NULL, objv[k], &len) == TCL_OK && len > nl) {
	    nl = len;
	}
    }
    rc = TCL_CONTINUE;
    if (Tcl_LimitTypeEnabled(interp, TCL_LIMIT_COMMANDS)
	    || Tcl_LimitTypeEnabled(interp, TCL_LIMIT_TIME)) {
	nl = 0;			/* (limites : la boucle ordinaire) */
    }
    if (nl >= VEC_MIN_INDEX) {
	av = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) (objc - 1));
	av[0] = Tcl_NewStringObj(isLmap ? "lmap" : "foreach", -1);
	Tcl_IncrRefCount(av[0]);
	memcpy(av + 1, objv + 2, sizeof(Tcl_Obj *) * (size_t) (objc - 2));
	rc = TclVecEachloop(interp, isLmap, objc - 1, av);
	if (rc != TCL_OK && rc != TCL_ERROR) {
	    rc = TCL_CONTINUE;	/* (jamais break ni continue ici) */
	}
	Tcl_DecrRefCount(av[0]);
	Tcl_Free(av);
    }
    if (rc == TCL_CONTINUE) {
	/* {0 L1 L2 ...} (v18m : faite d'un coup) */
	Tcl_Obj *lsmall[9], **le = (objc <= 17) ? lsmall
		: (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) objc);
	Tcl_Size m = 0;

	le[m++] = Tcl_NewWideIntObj(0);
	for (k = 3; k < objc - 1; k += 2) {
	    le[m++] = objv[k];
	}
	r = Tcl_NewListObj(m, le);
	if (le != lsmall) {
	    Tcl_Free(le);
	}
	Tcl_ResetResult(interp);
	Tcl_SetObjResult(interp, r);
	return TCL_OK;
    }
    if (rc != TCL_OK) {
	return rc;
    }
    {
	Tcl_Obj *pair[2];

	pair[0] = Tcl_NewWideIntObj(1);
	pair[1] = Tcl_GetObjResult(interp);
	r = Tcl_NewListObj(2, pair);
	Tcl_SetObjResult(interp, r);
    }
    return TCL_OK;
}
