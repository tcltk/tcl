/*
 * tclTypes.c --
 *
 *	Table de types (une par interpréteur, globale), interning, validation,
 *	inclusion, cast et commande "type" (spécification §4, §5, §7). Les
 *	descripteurs vivent autant que l'interpréteur. L'ANALYSE de la grammaire
 *	des types (opérateurs . = ; , et accolades) est dans tclTypeParse.c.
 */

#include "tclTypesInt.h"
#include "tclCompile.h"
#include "tclTomMath.h"
#include <ctype.h>
#include <stddef.h>
#include <math.h>

/* v18m : les interrupteurs TCL_TYPE_NO…, relus quand l'environnement change */
#define VEC_ENV_NOVECLOOP	1
#define VEC_ENV_NOSCRIPTLOOP	2
#define VEC_ENV_NOBLOCK		4
#define VEC_ENV_NOTUPLE		8
#define VEC_ENV_NOSTRAIGHT	16	/* TCL_TYPE_NOSTRAIGHT : pas de
					 * programme en ligne droite */
#define VEC_ENV_NOLINEAR	32	/* TCL_TYPE_NOLINEAR : la voie
					 * complexe par l'arbre (MEval) */
#define VEC_ENV_NONEST		64	/* TCL_TYPE_NONEST : pas de boucles
					 * imbriquées */
#define VEC_ENV_NOGRAPH		128	/* TCL_TYPE_NOGRAPH : pas de graphe pour
					 * un corps de lmap (v18n) */
static int VecEnv(int which);
static void SLFreeAny(void *p);
static void VecNestFreeAny(void *p);
static void DecrIf(Tcl_Obj *o);
static int VecNestForm(Tcl_Interp *interp, const char *body, Tcl_Size len);
static TclVecEachloopProc VecNestLoop;
static Tcl_ObjCmdProc2 StraightObjCmd;
static Tcl_ObjCmdProc2 ExprParseObjCmd;
static Tcl_ObjCmdProc2 ExprFormatObjCmd;
static Tcl_ObjCmdProc2 ExprLiteralObjCmd;

static TypeData *
GetData(Tcl_Interp *interp)
{
    /* gardé dans l'interpréteur (Interp.typesData), posé par TclTypesInit */
    return (TypeData *) ((Interp *) interp)->typesData;
}

/* (uid, gen) de la table de types de l'interpréteur : 0 si aucune. */
int
TclTypesGeneration(Tcl_Interp *interp, size_t *uidPtr, size_t *genPtr)
{
    TypeData *d = GetData(interp);

    if (d == NULL) {
	return 0;
    }
    TclTypesSync(d);
    *uidPtr = d->uid;
    *genPtr = d->gen;
    if (d->nNs > 0) {
	/* v16u : la résolution d'un nom dépend de l'espace courant et de son
	 * chemin (namespace path) : ils entrent dans la génération. */
	Namespace *ns = (Namespace *) TclGetCurrentNamespace(interp);

	*genPtr = (d->gen * (size_t) 0x9E3779B97F4A7C15ULL) ^ ns->nsId;
	*genPtr = (*genPtr * (size_t) 0x9E3779B97F4A7C15ULL)
		^ (size_t) ns->resolverEpoch;
    }
    return 1;
}

/* v16y : les noms de types définis (pour les suggestions de type debug). */
Tcl_Obj *
TclTypesNames(Tcl_Interp *interp)
{
    TypeData *d = GetData(interp);
    Tcl_Obj *res = Tcl_NewListObj(0, NULL);
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;

    if (d == NULL) {
	return res;
    }
    for (hPtr = Tcl_FirstHashEntry(&d->names, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	Tcl_ListObjAppendElement(NULL, res, Tcl_NewStringObj(
		(const char *) Tcl_GetHashKey(&d->names, hPtr), -1));
    }
    return res;
}

/* --------------------------------------------------------------------
 * v16u : espaces de noms des types
 *
 * Un type défini dans ::geom est rangé sous ::geom::point ; un type global
 * sous son nom simple. Un nom est résolu comme une commande : l'espace
 * courant, son chemin (namespace path), puis l'espace global. Quand un
 * espace est supprimé, ses types perdent leur nom (les valeurs gardent
 * leur descripteur).
 * -------------------------------------------------------------------- */

/* Un nom de type : des mots, séparés par "::" ; "::" en tête possible. */
Tcl_Size
TclTypeNameSpan(const char *p, const char *end)
{
    const char *q = p;

    for (;;) {
	while (q < end && TclTypeIsNameChar(*q)) {
	    q++;
	}
	if (q + 2 < end && q[0] == ':' && q[1] == ':'
		&& TclTypeIsNameChar(q[2])) {
	    q += 2;
	    continue;
	}
	return q - p;
    }
}

/* L'espace où se résolvent les noms : celui d'une famille pendant
 * l'analyse de son corps, sinon l'espace courant. */
static Namespace *
CtxNs(Tcl_Interp *interp, TypeData *d)
{
    if (d != NULL && d->ctxNs != NULL) {
	return d->ctxNs;
    }
    return interp ? (Namespace *) TclGetCurrentNamespace(interp) : NULL;
}

static int
NsIsGlobal(Tcl_Interp *interp, Namespace *ns)
{
    return ns == NULL || interp == NULL
	    || ns == ((Interp *) interp)->globalNsPtr;
}

static int
NsDead(const TypeNs *r)
{
    return r->nsPtr->nsId != r->nsId
	    || (r->nsPtr->flags & (NS_DYING | NS_DEAD));
}

static int
HasPrefix(const char *k, const char *prefix, size_t plen)
{
    return strncmp(k, prefix, plen) == 0;
}

/* Les noms d'un espace supprimé (et de ses enfants) disparaissent. */
static void
PurgeNs(TypeData *d, const char *prefix, size_t plen)
{
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr, *next;

    for (hPtr = Tcl_FirstHashEntry(&d->names, &search); hPtr != NULL;
	    hPtr = next) {
	next = Tcl_NextHashEntry(&search);
	if (HasPrefix((const char *) Tcl_GetHashKey(&d->names, hPtr), prefix,
		plen)) {
	    Tcl_DeleteHashEntry(hPtr);
	}
    }
    for (hPtr = Tcl_FirstHashEntry(&d->generics, &search); hPtr != NULL;
	    hPtr = next) {
	next = Tcl_NextHashEntry(&search);
	if (HasPrefix((const char *) Tcl_GetHashKey(&d->generics, hPtr),
		prefix, plen)) {
	    /* la famille sert encore à ses instances : gardée sous une clé
	     * qui n'est pas un nom (comme type forget) */
	    void *g = Tcl_GetHashValue(hPtr);
	    char key[64];
	    int isNew;

	    Tcl_DeleteHashEntry(hPtr);
	    snprintf(key, sizeof(key), "\1forgotten\1%p", g);
	    Tcl_SetHashValue(Tcl_CreateHashEntry(&d->generics, key, &isNew),
		    g);
	}
    }
    for (hPtr = Tcl_FirstHashEntry(&d->converts, &search); hPtr != NULL;
	    hPtr = next) {
	const char *k = (const char *) Tcl_GetHashKey(&d->converts, hPtr);
	const char *sep = strchr(k, '\1');

	next = Tcl_NextHashEntry(&search);
	if (HasPrefix(k + (*k == '@'), prefix, plen) || (sep != NULL
		&& HasPrefix(sep + 1 + (sep[1] == '@'), prefix, plen))) {
	    Tcl_DecrRefCount((Tcl_Obj *) Tcl_GetHashValue(hPtr));
	    Tcl_DeleteHashEntry(hPtr);
	}
    }
}

void
TclTypesSync(TypeData *d)
{
    Tcl_Size i = 0;

    while (i < d->nNs) {
	TypeNs *r = &d->nss[i];

	if (!NsDead(r)) {
	    i++;
	    continue;
	}
	PurgeNs(d, r->prefix, r->plen);
	TclNsDecrRefCount(r->nsPtr);
	Tcl_Free(r->prefix);
	d->nss[i] = d->nss[--d->nNs];
	d->gen++;
    }
}

static void
RegisterNs(TypeData *d, Namespace *ns)
{
    Tcl_Size i;
    TypeNs *r;

    for (i = 0; i < d->nNs; i++) {
	if (d->nss[i].nsPtr == ns && !NsDead(&d->nss[i])) {
	    return;
	}
    }
    if (d->nNs == d->capNs) {
	d->capNs = d->capNs ? 2 * d->capNs : 8;
	d->nss = (TypeNs *) Tcl_Realloc(d->nss, d->capNs * sizeof(TypeNs));
    }
    r = &d->nss[d->nNs++];
    r->nsPtr = ns;
    ns->refCount++;
    r->nsId = ns->nsId;
    r->plen = strlen(ns->fullName) + 2;
    r->prefix = (char *) Tcl_Alloc(r->plen + 1);
    snprintf(r->prefix, r->plen + 1, "%s::", ns->fullName);
    d->gen++;
}

static const char *const reservedNames[] = {
    "int", "double", "string", "list", "dict", "array", "var", "any", "flag",
    "type", "at", "bare", "typed", "noted", "typednoted", NULL
};

/*
 * TclTypesQualify --
 *	Le nom sous lequel « type def NAME » range un type : NAME qualifié par
 *	l'espace courant (ou par l'espace qu'il nomme), le nom simple pour un
 *	type global. Les arguments d'une famille, NAME(...), suivent tels quels.
 */
int
TclTypesQualify(Tcl_Interp *interp, TypeData *d, const char *name,
	Tcl_DString *dsPtr)
{
    const char *paren = strchr(name, '(');
    size_t blen = paren ? (size_t) (paren - name) : strlen(name);
    const char *last = NULL, *p, *tail;
    Namespace *ns;
    int i;

    for (p = name; p + 1 < name + blen; p++) {
	if (p[0] == ':' && p[1] == ':') {
	    last = p;
	}
    }
    if (last == NULL) {
	ns = interp ? (Namespace *) TclGetCurrentNamespace(interp) : NULL;
	tail = name;
    } else {
	tail = last + 2;
	while (last > name && last[-1] == ':') {
	    last--;
	}
	if (last == name) {
	    ns = interp ? ((Interp *) interp)->globalNsPtr : NULL;
	} else {
	    Tcl_DString nd;

	    Tcl_DStringInit(&nd);
	    Tcl_DStringAppend(&nd, name, last - name);
	    ns = (Namespace *) Tcl_FindNamespace(interp,
		    Tcl_DStringValue(&nd), NULL, 0);
	    if (ns == NULL) {
		ERR(interp, "NAME", "type \"%s\": unknown namespace \"%s\"",
			name, Tcl_DStringValue(&nd));
		Tcl_DStringFree(&nd);
		return TCL_ERROR;
	    }
	    Tcl_DStringFree(&nd);
	}
    }
    if (tail >= name + blen) {
	ERR(interp, "NAME", "bad type name \"%s\"", name);
	return TCL_ERROR;
    }
    Tcl_DStringInit(dsPtr);
    if (!NsIsGlobal(interp, ns)) {
	for (i = 0; reservedNames[i] != NULL; i++) {
	    if (strlen(reservedNames[i]) == (size_t) (name + blen - tail)
		    && strncmp(tail, reservedNames[i], name + blen - tail) == 0) {
		ERR(interp, "NAME", "type \"%s\" is reserved: a built-in type "
			"cannot be redefined in a namespace", reservedNames[i]);
		return TCL_ERROR;
	    }
	}
	TclTypesSync(d);
	RegisterNs(d, ns);
	Tcl_DStringAppend(dsPtr, ns->fullName, TCL_AUTO_LENGTH);
	Tcl_DStringAppend(dsPtr, "::", 2);
    }
    Tcl_DStringAppend(dsPtr, tail, TCL_AUTO_LENGTH);
    return TCL_OK;
}

/*
 * TclTypesFindName --
 *	Résout NAME (len octets) dans TABLE (les noms ou les familles) :
 *	::a::b absolu ; a::b dans l'espace courant puis global ; b dans
 *	l'espace courant, son chemin, puis global. SELFNAME : le type en cours
 *	de définition (déjà qualifié), reconnu avant la table (*isSelfPtr).
 */
static int
TryKey(TypeData *d, Tcl_HashTable *table, Tcl_DString *ds,
	const char *selfName, Tcl_HashEntry **hPtrPtr, int *isSelfPtr)
{
    const char *k = Tcl_DStringValue(ds);

    if (selfName != NULL && strcmp(k, selfName) == 0) {
	if (isSelfPtr != NULL) {
	    *isSelfPtr = 1;
	}
	return 1;
    }
    *hPtrPtr = Tcl_FindHashEntry(table, k);
    (void) d;
    return *hPtrPtr != NULL;
}

Tcl_HashEntry *
TclTypesFindName(Tcl_Interp *interp, TypeData *d, Tcl_HashTable *table,
	const char *name, Tcl_Size len, const char *selfName, int *isSelfPtr)
{
    Tcl_DString ds;
    Tcl_HashEntry *hPtr = NULL;
    Namespace *ns;
    const char *qual;
    Tcl_Size i;

    if (isSelfPtr != NULL) {
	*isSelfPtr = 0;
    }
    if (len < 0) {
	len = (Tcl_Size) strlen(name);
    }
    TclTypesSync(d);
    Tcl_DStringInit(&ds);
    qual = NULL;
    for (i = 0; i + 1 < len; i++) {
	if (name[i] == ':' && name[i + 1] == ':') {
	    qual = name + i;
	    break;
	}
    }
    if (qual == name) {
	/* ::a::b, ou ::b (global) */
	const char *rest = name + 2;
	Tcl_Size rlen = len - 2, j;
	int more = 0;

	for (j = 0; j + 1 < rlen; j++) {
	    if (rest[j] == ':' && rest[j + 1] == ':') {
		more = 1;
	    }
	}
	if (more) {
	    Tcl_DStringAppend(&ds, name, len);
	} else {
	    Tcl_DStringAppend(&ds, rest, rlen);
	}
	TryKey(d, table, &ds, selfName, &hPtr, isSelfPtr);
	Tcl_DStringFree(&ds);
	return hPtr;
    }
    ns = CtxNs(interp, d);
    if (d->nNs > 0 && !NsIsGlobal(interp, ns)) {
	Tcl_DStringAppend(&ds, ns->fullName, TCL_AUTO_LENGTH);
	Tcl_DStringAppend(&ds, "::", 2);
	Tcl_DStringAppend(&ds, name, len);
	if (TryKey(d, table, &ds, selfName, &hPtr, isSelfPtr)) {
	    goto done;
	}
    }
    if (qual == NULL && d->nNs > 0 && ns != NULL
	    && ns->commandPathLength > 0) {
	for (i = 0; i < ns->commandPathLength; i++) {
	    Namespace *pns = ns->commandPathArray[i].nsPtr;

	    if (pns == NULL) {
		continue;
	    }
	    Tcl_DStringSetLength(&ds, 0);
	    if (!NsIsGlobal(interp, pns)) {
		Tcl_DStringAppend(&ds, pns->fullName, TCL_AUTO_LENGTH);
		Tcl_DStringAppend(&ds, "::", 2);
	    }
	    Tcl_DStringAppend(&ds, name, len);
	    if (TryKey(d, table, &ds, selfName, &hPtr, isSelfPtr)) {
		goto done;
	    }
	}
    }
    Tcl_DStringSetLength(&ds, 0);
    if (qual != NULL) {
	Tcl_DStringAppend(&ds, "::", 2);	/* a::b : ::a::b */
    }
    Tcl_DStringAppend(&ds, name, len);
    TryKey(d, table, &ds, selfName, &hPtr, isSelfPtr);
  done:
    Tcl_DStringFree(&ds);
    return hPtr;
}

void
TclTypesBump(TypeData *d)
{
    d->gen++;
}

static char *
DupStr(const char *s, Tcl_Size len)
{
    char *r = (char *) Tcl_Alloc(len + 1);

    memcpy(r, s, len);
    r[len] = '\0';
    return r;
}

static TclType *
NewType(TypeData *d, TclTypeKind kind, const char *name)
{
    TclType *tp = (TclType *) Tcl_Alloc(sizeof(TclType));

    memset(tp, 0, sizeof(TclType));
    tp->kind = kind;
    tp->name = DupStr(name, (Tcl_Size) strlen(name));
    tp->owner = d;
    if (d->nAll == d->capAll) {
	d->capAll = d->capAll ? 2 * d->capAll : 32;
	d->all = (TclType **) Tcl_Realloc(d->all,
		d->capAll * sizeof(TclType *));
    }
    d->all[d->nAll++] = tp;
    return tp;
}

static void CopyInto(TclType *into, const TclType *res);


static TclType *
Builtin(TypeData *d, TclTypeKind kind, const char *name)
{
    int isNew;
    TclType *tp = NewType(d, kind, name);

    tp->reserved = 1;
    Tcl_SetHashValue(Tcl_CreateHashEntry(&d->names, name, &isNew), tp);
    return tp;
}

void
TclTypesFreeFields(TclTypeField *fields, Tcl_Size n)
{
    Tcl_Size i;

    for (i = 0; i < n; i++) {
	if (fields[i].name != NULL) {
	    Tcl_DecrRefCount(fields[i].name);
	}
	if (fields[i].literal != NULL) {
	    Tcl_DecrRefCount(fields[i].literal);
	}
	if (fields[i].defval != NULL) {
	    Tcl_DecrRefCount(fields[i].defval);
	}
	if (fields[i].defcmd != NULL) {
	    Tcl_DecrRefCount(fields[i].defcmd);
	}
    }
    Tcl_Free(fields);
}

void
TclTypesFreeKeys(TclDictKey *keys, Tcl_Size n)
{
    Tcl_Size i;

    for (i = 0; i < n; i++) {
	if (keys[i].name != NULL) {
	    Tcl_DecrRefCount(keys[i].name);
	}
	if (keys[i].defval != NULL) {
	    Tcl_DecrRefCount(keys[i].defval);
	}
	if (keys[i].defcmd != NULL) {
	    Tcl_DecrRefCount(keys[i].defcmd);
	}
    }
    Tcl_Free(keys);
}

static void PredProgFree(TclType *tp);
static void FreeTypeData(TypeData *d);

void
TclTypeHold(const TclType *tp)
{
    if (tp != NULL && tp->owner != NULL) {
	tp->owner->refs++;
    }
}

void
TclTypeRelease(const TclType *tp)
{
    TypeData *d;

    if (tp == NULL || (d = tp->owner) == NULL) {
	return;
    }
    if (--d->refs == 0 && d->dead) {
	FreeTypeData(d);
    }
}

/*
 * L'interpréteur est supprimé. Les valeurs typées qui lui survivent (passées
 * à un autre interpréteur, gardées par le C) gardent la table en vie : on
 * n'en libère ici que ce qui peut contenir des valeurs (défauts, arguments
 * des familles, règles de conversion), qui sinon la garderaient en vie pour
 * toujours, et on attend la dernière référence.
 */
/* v16z : vide le cache des lambdas annotées (apply {T}{...}). */
static void
LambdasFlush(TypeData *d)
{
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;

    for (hPtr = Tcl_FirstHashEntry(&d->lambdas, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	Tcl_DecrRefCount((Tcl_Obj *) Tcl_GetHashValue(hPtr));
	Tcl_DeleteHashEntry(hPtr);
    }
}

static void
DeleteData(void *clientData, Tcl_Interp *interp)
{
    TypeData *d = (TypeData *) clientData;
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;
    Tcl_Size i, j;

    if (interp != NULL && ((Interp *) interp)->typesData == d) {
	((Interp *) interp)->typesData = NULL;
    }
    d->dead = 1;
    d->interp = NULL;
    d->refs++;				/* pendant le nettoyage */
    for (hPtr = Tcl_FirstHashEntry(&d->converts, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	Tcl_DecrRefCount((Tcl_Obj *) Tcl_GetHashValue(hPtr));
    }
    Tcl_DeleteHashTable(&d->converts);
    Tcl_InitHashTable(&d->converts, TCL_STRING_KEYS);
    LambdasFlush(d);
    for (i = 0; i < d->nAll; i++) {
	TclType *tp = d->all[i];

	for (j = 0; tp->fields != NULL && j < tp->nfields; j++) {
	    if (tp->fields[j].defval != NULL) {
		Tcl_Obj *o = tp->fields[j].defval;

		tp->fields[j].defval = NULL;
		Tcl_DecrRefCount(o);
	    }
	    if (tp->fields[j].defcmd != NULL) {
		Tcl_Obj *o = tp->fields[j].defcmd;

		tp->fields[j].defcmd = NULL;
		Tcl_DecrRefCount(o);
	    }
	}
	for (j = 0; tp->keys != NULL && j < tp->nkeys; j++) {
	    if (tp->keys[j].defval != NULL) {
		Tcl_Obj *o = tp->keys[j].defval;

		tp->keys[j].defval = NULL;
		Tcl_DecrRefCount(o);
	    }
	    if (tp->keys[j].defcmd != NULL) {
		Tcl_Obj *o = tp->keys[j].defcmd;

		tp->keys[j].defcmd = NULL;
		Tcl_DecrRefCount(o);
	    }
	}
	if (tp->familyArgs != NULL) {
	    Tcl_Obj *o = tp->familyArgs;

	    tp->familyArgs = NULL;
	    Tcl_DecrRefCount(o);
	}
	tp->predInterp = NULL;		/* v17u : plus d'évaluation */
    }
    for (i = 0; i < d->nNs; i++) {	/* v16u : les espaces de noms */
	TclNsDecrRefCount(d->nss[i].nsPtr);
	Tcl_Free(d->nss[i].prefix);
    }
    d->nNs = 0;
    if (d->nss != NULL) {
	Tcl_Free(d->nss);
	d->nss = NULL;
    }
    d->ctxNs = NULL;
    d->refs -= 2;			/* le nettoyage, l'interpréteur */
    if (d->refs == 0) {
	FreeTypeData(d);
    }
}

static void
FreeTypeData(TypeData *d)
{
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;
    Tcl_Size i;

    for (hPtr = Tcl_FirstHashEntry(&d->converts, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	Tcl_DecrRefCount((Tcl_Obj *) Tcl_GetHashValue(hPtr));
    }
    for (i = 0; i < d->nAll; i++) {
	if (d->all[i]->fields != NULL) {
	    TclTypesFreeFields(d->all[i]->fields, d->all[i]->nfields);
	}
	if (d->all[i]->keys != NULL) {
	    TclTypesFreeKeys(d->all[i]->keys, d->all[i]->nkeys);
	}
	if (d->all[i]->familyArgs != NULL) {
	    Tcl_DecrRefCount(d->all[i]->familyArgs);
	}
	if (d->all[i]->pred != NULL) {
	    Tcl_DecrRefCount(d->all[i]->pred);
	}
	PredProgFree(d->all[i]);
	TclTypeProfileFree(d->all[i]);
	if (d->all[i]->compact != NULL) {
	    TclCompactLayoutRelease(d->all[i]->compact);
	}
	if (d->all[i]->variants != NULL) {
	    Tcl_Free(d->all[i]->variants);
	}
	Tcl_Free(d->all[i]->name);
	Tcl_Free(d->all[i]);
    }
    Tcl_Free(d->all);
    for (i = 0; i < d->nBlobs; i++) {
	Tcl_Free(d->blobs[i]);
    }
    Tcl_Free(d->blobs);
    TclTypesFreeGenerics(d);
    Tcl_DeleteHashTable(&d->generics);
    Tcl_DeleteHashTable(&d->instances);
    Tcl_DeleteHashTable(&d->names);
    Tcl_DeleteHashTable(&d->canon);
    Tcl_DeleteHashTable(&d->parsed);
    Tcl_DeleteHashTable(&d->converts);
    if (d->specs != NULL) {
	Tcl_Free(d->specs);
	d->specs = NULL;
	d->nSpecs = d->capSpecs = 0;
    }
    Tcl_DeleteHashTable(&d->derefs);
    LambdasFlush(d);
    Tcl_DeleteHashTable(&d->lambdas);
    Tcl_Free(d);
}

/*
 * TclTypeRunDefault --
 *
 *	Le défaut d'un champ peut être un script : {int}t = [clock seconds].
 *	Il est évalué au niveau global (les variables locales de l'appelant ne
 *	sont pas visibles) à CHAQUE construction d'une valeur, et son résultat
 *	est ensuite stocké : la valeur ne le rappelle plus.
 */

int
TclTypeRunDefault(Tcl_Interp *interp, const char *what, Tcl_Obj *script,
	Tcl_Obj **resultPtr)
{
    int rc;

    if (interp == NULL) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(script);
    rc = Tcl_EvalObjEx(interp, script, TCL_EVAL_GLOBAL);
    Tcl_DecrRefCount(script);
    if (rc != TCL_OK) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("cannot compute the default "
		"of %s: %s", what, Tcl_GetString(Tcl_GetObjResult(interp))));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "DEFAULT", (char *) NULL);
	return TCL_ERROR;
    }
    *resultPtr = Tcl_DuplicateObj(Tcl_GetObjResult(interp));
    Tcl_ResetResult(interp);
    return TCL_OK;
}

Tcl_Size
TclTypeFieldIndex(const TclType *tp, const char *name)
{
    Tcl_Size i;

    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].name != NULL
		&& strcmp(Tcl_GetString(tp->fields[i].name), name) == 0) {
	    return i;
	}
    }
    return -1;
}

/*
 * v18b : les types de variante. S/v est une somme qui a les variantes de S
 * mais n'en permet qu'une, v ; une valeur de S/v est une valeur de S (son
 * annotation nomme S et v, TypeRefObj). S/v/w restreint aussi la charge :
 * la variante w de la somme qu'est la charge de v.
 */

/* L'indice du membre NAME de tp (variante nommée ou littéral), ou -1. */
Tcl_Size
TclTypeMemberIndex(const TclType *tp, const char *name, Tcl_Size len)
{
    Tcl_Size i;

    if (len < 0) {
	len = (Tcl_Size) strlen(name);
    }
    for (i = 0; i < tp->nfields; i++) {
	Tcl_Size nl;
	const char *nm;

	if (tp->fields[i].name != NULL) {
	    nm = Tcl_GetStringFromObj(tp->fields[i].name, &nl);
	} else if (tp->kind == TCLT_SUM && tp->fields[i].literal != NULL) {
	    nm = Tcl_GetStringFromObj(tp->fields[i].literal, &nl);
	} else {
	    continue;
	}
	if (nl == len && memcmp(nm, name, len) == 0) {
	    return i;
	}
    }
    return -1;
}

/* v18b : un nom de membre écrit après « / » : tel quel si c'est un nom,
 * sinon entre guillemets (un littéral : binop/"+", pi/"3.14159") */
void
TclTypeAppendMemberName(Tcl_DString *ds, const char *name)
{
    const char *p;
    int plain = (name[0] != '\0');

    for (p = name; *p != '\0'; p++) {
	if (!TclTypeIsNameChar(*p)) {
	    plain = 0;
	    break;
	}
    }
    if (plain) {
	Tcl_DStringAppend(ds, name, -1);
	return;
    }
    Tcl_DStringAppend(ds, "\"", 1);
    for (p = name; *p != '\0'; p++) {
	if (*p == '"' || *p == '\\') {
	    Tcl_DStringAppend(ds, "\\", 1);
	}
	Tcl_DStringAppend(ds, p, 1);
    }
    Tcl_DStringAppend(ds, "\"", 1);
}

/* Le nom d'un membre (variante nommée, ou littéral) */
static const char *
MemberName(const TclType *tp, Tcl_Size i)
{
    return tp->fields[i].name != NULL ? Tcl_GetString(tp->fields[i].name)
	    : tp->fields[i].literal != NULL
	    ? Tcl_GetString(tp->fields[i].literal) : "?";
}

/*
 * Le type de variante (sum, idx), charge restreinte à payload (NULL : la
 * charge déclarée). sum est une somme racine (pas un type de variante).
 */
TclType *
TclTypeVariantOf(TclType *sum, Tcl_Size idx, TclType *payload)
{
    TypeData *d = sum->owner;
    TclType *vt;
    Tcl_DString name;
    Tcl_Size i;

    if (sum->variantOf != NULL) {
	if (idx != sum->variantIdx) {
	    return NULL;
	}
	if (payload == NULL) {
	    return sum;
	}
	sum = sum->variantOf;
    }
    if (payload == sum->fields[idx].type) {
	payload = NULL;
    }
    if (payload == NULL && sum->variants != NULL
	    && sum->variants[idx] != NULL) {
	return sum->variants[idx];
    }
    Tcl_DStringInit(&name);
    Tcl_DStringAppend(&name, sum->name, -1);
    Tcl_DStringAppend(&name, "/", 1);
    TclTypeAppendMemberName(&name, MemberName(sum, idx));
    if (payload != NULL) {
	/* la charge restreinte : son chemin de membres (temp/fahrenheit sous
	 * mesure/some : /fahrenheit) */
	const TclType *p = payload;

	while (p != NULL && p->variantOf != NULL) {
	    Tcl_DStringAppend(&name, "/", 1);
	    TclTypeAppendMemberName(&name, MemberName(p->variantOf,
		    p->variantIdx));
	    p = p->fields[p->variantIdx].type;
	    if (p != NULL && p->variantOf == NULL) {
		break;
	    }
	}
	{
	    /* déjà interné ? (par son nom) */
	    Tcl_HashEntry *h = Tcl_FindHashEntry(&d->canon,
		    Tcl_DStringValue(&name));

	    if (h != NULL) {
		vt = (TclType *) Tcl_GetHashValue(h);
		if (vt->variantOf == sum && vt->variantIdx == idx
			&& vt->fields[idx].type == payload) {
		    Tcl_DStringFree(&name);
		    return vt;
		}
	    }
	}
    }
    vt = NewType(d, TCLT_SUM, Tcl_DStringValue(&name));
    vt->sumMode = sum->sumMode;
    vt->variantOf = sum;
    vt->variantIdx = idx;
    vt->nfields = sum->nfields;
    vt->fields = (TclTypeField *) Tcl_Alloc(sum->nfields
	    * sizeof(TclTypeField));
    for (i = 0; i < sum->nfields; i++) {
	vt->fields[i] = sum->fields[i];
	if (vt->fields[i].name != NULL) {
	    Tcl_IncrRefCount(vt->fields[i].name);
	}
	if (vt->fields[i].literal != NULL) {
	    Tcl_IncrRefCount(vt->fields[i].literal);
	}
	if (vt->fields[i].defval != NULL) {
	    Tcl_IncrRefCount(vt->fields[i].defval);
	}
	if (vt->fields[i].defcmd != NULL) {
	    Tcl_IncrRefCount(vt->fields[i].defcmd);
	}
    }
    if (payload != NULL) {
	int isNew;

	vt->fields[idx].type = payload;
	Tcl_SetHashValue(Tcl_CreateHashEntry(&d->canon,
		Tcl_DStringValue(&name), &isNew), vt);
    } else {
	if (sum->variants == NULL) {
	    sum->variants = (TclType **) Tcl_Alloc(sum->nfields
		    * sizeof(TclType *));
	    memset(sum->variants, 0, sum->nfields * sizeof(TclType *));
	}
	sum->variants[idx] = vt;
    }
    Tcl_DStringFree(&name);
    return vt;
}

/* Le type sous un nominal scalaire (une somme, un produit nommés le sont
 * eux-mêmes). */
static TclType *
MemberBase(TclType *tp)
{
    while (tp != NULL && tp->kind != TCLT_SUM && tp->kind != TCLT_PRODUCT
	    && tp->under != NULL) {
	tp = tp->under;
    }
    return tp;
}

/*
 * v18b : T/m1/m2... : les membres d'un type. Une somme : sa variante (un
 * type de variante) ; un type de variante : la variante de sa charge (la
 * charge est restreinte) ; un produit : le type du champ.
 */
TclType *
TclTypeMember(Tcl_Interp *interp, TypeData *d, TclType *tp, const char *p,
	Tcl_Size len)
{
    const char *end = p + len;

    (void) d;
    while (p < end) {
	const char *m, *q;
	Tcl_Size i;
	TclType *b;

	if (*p != '/') {
	    ERR(interp, "BADMEMBER", "bad member \"%.*s\"", (int) (end - p), p);
	    return NULL;
	}
	m = p + 1;
	if (m < end && *m == '"') {
	    /* /"a b" : un littéral entre guillemets */
	    Tcl_DString un;
	    const char *r;

	    Tcl_DStringInit(&un);
	    for (r = m + 1; r < end && *r != '"'; r++) {
		if (*r == '\\' && r + 1 < end) {
		    r++;
		}
		Tcl_DStringAppend(&un, r, 1);
	    }
	    if (r >= end) {
		Tcl_DStringFree(&un);
		ERR(interp, "BADMEMBER", "missing \" in member %.*s",
			(int) (end - p), p);
		return NULL;
	    }
	    q = r + 1;
	    b = MemberBase(tp);
	    if (b == NULL || b->kind != TCLT_SUM || b->variantOf != NULL
		    || (i = TclTypeMemberIndex(b, Tcl_DStringValue(&un),
			Tcl_DStringLength(&un))) < 0) {
		ERR(interp, "UNKNOWN", "%s has no variant %.*s", tp->name,
			(int) (q - m), m);
		Tcl_DStringFree(&un);
		return NULL;
	    }
	    Tcl_DStringFree(&un);
	    tp = TclTypeVariantOf(b, i, NULL);
	    p = q;
	    continue;
	}
	for (q = m; q < end && *q != '/'; q++) {
	}
	b = MemberBase(tp);
	if (b != NULL && b->variantOf != NULL) {
	    /* S/v/w : w est une variante de la charge de v */
	    TclType *pl = b->fields[b->variantIdx].type, *pb, *sub;

	    pb = MemberBase(pl);
	    if (pb == NULL || pb->kind != TCLT_SUM) {
		ERR(interp, "BADMEMBER", "%s: the value of variant %s is %s, "
			"not a sum: \"/%.*s\" names nothing in it", b->name,
			MemberName(b->variantOf, b->variantIdx),
			pl != NULL ? pl->name : "a literal", (int) (q - m), m);
		return NULL;
	    }
	    sub = TclTypeMember(interp, d, pl, p, q - p);
	    if (sub == NULL) {
		return NULL;
	    }
	    tp = TclTypeVariantOf(b->variantOf, b->variantIdx, sub);
	} else if (b != NULL && b->kind == TCLT_SUM) {
	    i = TclTypeMemberIndex(b, m, q - m);
	    if (i < 0) {
		ERR(interp, "UNKNOWN", "%s has no variant \"%.*s\"", b->name,
			(int) (q - m), m);
		return NULL;
	    }
	    tp = TclTypeVariantOf(b, i, NULL);
	} else if (b != NULL && b->kind == TCLT_PRODUCT) {
	    i = TclTypeMemberIndex(b, m, q - m);
	    if (i < 0 || b->fields[i].type == NULL) {
		ERR(interp, "UNKNOWN", "%s has no field \"%.*s\"", b->name,
			(int) (q - m), m);
		return NULL;
	    }
	    tp = b->fields[i].type;
	} else {
	    ERR(interp, "BADMEMBER", "%s is neither a product nor a sum: "
		    "\"/%.*s\" names nothing in it", tp->name, (int) (q - m),
		    m);
	    return NULL;
	}
	if (tp == NULL) {
	    ERR(interp, "BADMEMBER", "bad member \"%.*s\"", (int) (q - m), m);
	    return NULL;
	}
	p = q;
    }
    return tp;
}

/*
 * "any" et les méta-types (v17e) : bare, typed, noted, typednoted, et
 * leurs unions (type def annotee {noted | typednoted}). Une valeur y entre
 * telle quelle, son type et ses notes gardés, si son méta-type y est
 * (TclTypeMetaCheck) : une exigence, pas une conversion. any est l'union
 * des quatre, l'absence d'exigence.
 */
int
TclTypeMetaMask(const TclType *tp)
{
    Tcl_Size i;
    int m = 0;

    if (tp == NULL) {
	return 0;
    }
    if (tp->metaMask != 0) {
	return tp->metaMask;
    }
    if (tp->kind == TCLT_SUM && tp->sumMode == TCLT_SUM_UNION
	    && tp->nfields > 0) {
	for (i = 0; i < tp->nfields; i++) {
	    const TclType *ft = tp->fields[i].type;

	    if (ft == NULL || ft->metaMask == 0) {
		return 0;
	    }
	    m |= ft->metaMask;
	}
    }
    return m;
}

int
TclTypeIsAny(const TclType *tp)
{
    return TclTypeMetaMask(tp) != 0;
}

const char *
TclMetaName(TclMeta m)
{
    switch (m) {
    case TCL_META_BARE: return "bare";
    case TCL_META_TYPED: return "typed";
    case TCL_META_NOTED: return "noted";
    case TCL_META_TYPED_NOTED: return "typednoted";
    }
    return "?";
}

/*
 * La valeur v entre-t-elle dans tp ? TCL_OK si tp n'est pas un méta-type,
 * ou si l'état de v y est. Sinon le message (« expected a typed value but
 * got a bare value »).
 */
int
TclTypeMetaCheck(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *objPtr)
{
    int mask = TclTypeMetaMask(tp);
    TclMeta m;

    if (mask == 0 || mask == TCL_META_ANY) {
	return TCL_OK;
    }
    m = TclAnnotMeta(objPtr);
    if (mask & m) {
	return TCL_OK;
    }
    if (interp != NULL) {
	TclType *vt = NULL;
	Tcl_Obj *msg;

	(void) TclAnnotInfo(objPtr, NULL, &vt, NULL, NULL);
	msg = (tp->metaMask != 0)
		? Tcl_ObjPrintf("expected a %s value but got a %s value",
			tp->name, TclMetaName(m))
		: Tcl_ObjPrintf("expected %s but got a %s value", tp->name,
			TclMetaName(m));
	if (vt != NULL) {
	    Tcl_AppendPrintfToObj(msg, " (%s)", vt->name);
	} else {
	    Tcl_AppendPrintfToObj(msg, " \"%s\"", Tcl_GetString(objPtr));
	}
	Tcl_SetObjResult(interp, msg);
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "META", (char *) NULL);
    }
    return TCL_ERROR;
}

int
TclTypeIsPlainString(const TclType *tp)
{
    return tp->kind == TCLT_STRING && !tp->nominal && !TclTypeIsAny(tp);
}

/* --------------------------------------------------------------------
 * Constructeurs de types anonymes internés
 *
 * Une collection est identifiée par sa structure : l'arité d'une liste et
 * les clés d'un dictionnaire font partie du nom canonique, car list(2).int
 * et list.int sont deux types distincts.
 * -------------------------------------------------------------------- */

static void
AppendSize(Tcl_DString *ds, Tcl_Size n)
{
    char buf[40];

    snprintf(buf, sizeof(buf), "%lld", (long long) n);
    Tcl_DStringAppend(ds, buf, TCL_AUTO_LENGTH);
}

static TclType *
Intern(TypeData *d, Tcl_DString *ds, TclTypeKind kind, TclType *elem,
	int *isNewPtr)
{
    int isNew;
    Tcl_HashEntry *hPtr = Tcl_CreateHashEntry(&d->canon,
	    Tcl_DStringValue(ds), &isNew);
    TclType *tp;

    if (isNew) {
	tp = NewType(d, kind, Tcl_DStringValue(ds));
	tp->elem = elem;
	tp->key = d->tString;		/* les clés sont toujours du texte */
	Tcl_SetHashValue(hPtr, tp);
    } else {
	tp = (TclType *) Tcl_GetHashValue(hPtr);
    }
    *isNewPtr = isNew;
    return tp;
}

TclType *
TclTypesMakeList(TypeData *d, TclType *elem)
{
    return TclTypesMakeListN(d, elem, -1);
}

/*
 * list.T écrit explicitement. Pour T = string c'est "list<string>", type
 * distinct de la liste nue "list" : ses éléments sont atomiques (enveloppés
 * à la lecture, un élément n'est pas redécoupé en mots), alors que ceux de
 * "list" restent du texte Tcl ordinaire. Les deux se contiennent mutuellement.
 */
TclType *
TclTypesMakeListExplicit(TypeData *d, TclType *elem)
{
    Tcl_DString ds;
    TclType *tp;
    int isNew;

    if (elem != d->tString) {
	return TclTypesMakeListN(d, elem, -1);
    }
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, "list<string>", TCL_AUTO_LENGTH);
    tp = Intern(d, &ds, TCLT_LIST, elem, &isNew);
    if (isNew) {
	tp->arity = -1;
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/* Deux types « identiques » pour les contrôles d'affectation : le même
 * descripteur, ou list et list<string>. */
int
TclTypeSame(const TclType *a, const TclType *b)
{
    return a == b || (a->kind == TCLT_LIST && b->kind == TCLT_LIST
	    && a->arity < 0 && b->arity < 0 && !a->nominal && !b->nominal
	    && !a->lenRange && !b->lenRange
	    && a->elem == b->elem && a->elem->kind == TCLT_STRING
	    && !a->elem->nominal);
}

/*
 * Ensemble de valeurs d'un type numérique : classe (1 non signé, 2 signé,
 * 3 flottant) et largeur en bits (0 : non bornée, int et double). Rend 0 si
 * le type n'est pas numérique à représentation connue.
 */

static int
ValueSet(const TclType *tp, int builtinInt, int builtinDouble, int *bitsPtr)
{
    if (tp->binKind == TCLBIN_UINT || tp->binKind == TCLBIN_SINT
	    || tp->binKind == TCLBIN_FLOAT) {
	*bitsPtr = (int) (tp->binSize * 8);
	return tp->binKind == TCLBIN_UINT ? 1 : tp->binKind == TCLBIN_SINT
		? 2 : 3;
    }
    if (tp->kind == TCLT_INT && tp->bitWidth > 0) {
	*bitsPtr = (int) tp->bitWidth;
	return 1;
    }
    if (builtinInt) {
	*bitsPtr = 0;
	return 2;
    }
    if (builtinDouble) {
	*bitsPtr = 0;
	return 3;
    }
    return 0;
}

/*
 * TclTypeAssignable --
 *
 *	Même type, ou ÉLARGISSEMENT automatique. Seuls les raffinements
 *	(int(s,n), int(u,n), double(n), bitarray(n)) élargissent : ce
 *	sont les mêmes valeurs qu'un int ou un double, vues dans une plage. Un
 *	type défini par `type def` reste nominal : il élargit vers int, double
 *	ou un raffinement, mais rien d'autre n'entre dans lui.
 */

int
TclTypeAssignable(const TclType *expected, const TclType *got)
{
    int ek, gk, eb, gb;

    if (TclTypeSame(expected, got)) {
	return 1;
    }
    if (expected->pred != NULL) {
	return 0;	/* v17u : un prédicat se vérifie sur la valeur */
    }
    if (expected->binLink != NULL && expected->binLink->ref == got) {
	return 1;			/* l'adresse d'un lien de frontière */
    }
    if (expected->binBase != NULL || got->binBase != NULL) {
	/* at(..).T, S($champ), list($n).T : les mêmes valeurs que leur base */
	return TclTypeAssignable(expected->binBase ? expected->binBase : expected,
		got->binBase ? got->binBase : got);
    }
    ek = ValueSet(expected, expected->reserved
	    && strcmp(expected->name, "int") == 0, expected->reserved
	    && strcmp(expected->name, "double") == 0, &eb);
    gk = ValueSet(got, got->reserved && strcmp(got->name, "int") == 0,
	    got->reserved && strcmp(got->name, "double") == 0, &gb);
    if (ek == 0 || gk == 0) {
	return 0;
    }
    if (!expected->reserved && !expected->refine) {
	return 0;			/* nominal : rien d'autre n'y entre */
    }
    if (expected->bitWidth > 0 && got->bitWidth > 0
	    && expected->bitMsb0 != got->bitMsb0) {
	return 0;			/* l'indice 0 changerait de sens */
    }
    if (eb == 0) {
	/* int accepte tout entier ; double tout nombre */
	return ek == 2 ? (gk == 1 || gk == 2) : 1;
    }
    if (gb == 0) {
	return 0;			/* rétrécissement */
    }
    switch (ek) {
    case 1:
	return gk == 1 && gb <= eb;
    case 2:
	return (gk == 2 && gb <= eb) || (gk == 1 && gb < eb);
    default:
	return gk == 3 && gb <= eb;
    }
}

/*
 * Type GÉNÉRIQUE d'un nominal scalaire : on suit la chaîne des bases
 * (dist -> mm -> double ; port -> int(u,16)). Un type structurel, un
 * raffinement, ou un nominal composé (produit, liste...), est son propre
 * générique.
 */
const TclType *
TclTypeGenericOf(const TclType *tp)
{
    int depth;

    /* Un raffinement (int(u,8), bitarray(8)) est une contrainte de plage,
     * pas un nominal d'auteur : la chaîne s'y arrête. */
    for (depth = 0; tp != NULL && tp->nominal && !tp->refine
	    && tp->under != NULL && depth < 64; depth++) {
	tp = tp->under;
    }
    return tp;
}

/*
 * Un type GOT entre-t-il dans le contrat EXPECTED ? Oui s'il y est
 * assignable (même type, élargissement d'un raffinement), ou si l'un des
 * types de sa chaîne de bases l'est : un nominal s'efface devant sa base
 * (dist -> mm -> double, px -> int, port -> int(u,16) -> int). Deux
 * nominaux sans lien de chaîne ne sont jamais équivalents, même s'ils ont
 * le même générique (mm et kg) : il faut une conversion déclarée.
 */
int
TclTypeEnters(const TclType *expected, const TclType *got)
{
    const TclType *b;
    int depth;

    if (got != NULL && expected != NULL && got->formOf != NULL
	    && got->formOf == expected) {
	return 1;		/* 24/11 : une forme de T est un T */
    }
    for (b = got, depth = 0; b != NULL && depth < 64; b = b->under,
	    depth++) {
	if (TclTypeAssignable(expected, b)) {
	    return 1;
	}
	if (!b->nominal || b->refine) {
	    break;		/* fin de la chaîne : un type structurel */
	}
    }
    /*
     * Un nominal de collection (type def polygone list.point) n'a pas de
     * chaîne "under" : sa base est sa propre structure. Il entre dans une
     * collection STRUCTURELLE de même genre dont les éléments l'acceptent
     * (list.point, list(4).point, list($n).point, list) ; le nombre
     * d'éléments est vérifié ensuite, sur le contenu. Deux nominaux restent
     * distincts.
     */
    if (got != NULL && got->nominal && !got->refine && got->under == NULL
	    && !expected->nominal && expected->kind == got->kind
	    && (got->kind == TCLT_LIST || got->kind == TCLT_DICT)) {
	if (expected->kind == TCLT_LIST && expected->arity >= 0
		&& got->arity >= 0 && expected->arity != got->arity) {
	    return 0;
	}
	if (expected->elem == NULL || TclTypeIsAny(expected->elem)
		|| TclTypeIsPlainString(expected->elem)) {
	    return 1;
	}
	if (got->elem != NULL && TclTypeEnters(expected->elem, got->elem)) {
	    return 1;
	}
    }
    return 0;
}

/* list(N).elem : exactement N éléments. arity < 0 : liste ordinaire,
 * extensible. */
TclType *
TclTypesMakeListN(TypeData *d, TclType *elem, Tcl_Size arity)
{
    Tcl_DString ds;
    TclType *tp;
    int isNew;

    if (arity < 0 && elem == d->tString) {
	return d->tList;
    }
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, "list", TCL_AUTO_LENGTH);
    if (arity >= 0) {
	Tcl_DStringAppend(&ds, "(", 1);
	AppendSize(&ds, arity);
	Tcl_DStringAppend(&ds, ")", 1);
    }
    Tcl_DStringAppend(&ds, "<", 1);
    Tcl_DStringAppend(&ds, elem->name, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ">", 1);
    tp = Intern(d, &ds, TCLT_LIST, elem, &isNew);
    if (isNew) {
	tp->arity = arity;
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/*
 * v17g : list(LO:HI).elem, une liste extensible de LO à HI éléments (HI
 * < 0 : Inf). list(N:N) est list(N), list(0:Inf) est list.elem.
 */
TclType *
TclTypesMakeListRange(TypeData *d, TclType *elem, Tcl_Size lo, Tcl_Size hi)
{
    Tcl_DString ds;
    TclType *tp;
    int isNew;

    if (hi >= 0 && lo == hi) {
	return TclTypesMakeListN(d, elem, lo);
    }
    if (lo == 0 && hi < 0) {
	return TclTypesMakeListN(d, elem, -1);
    }
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, "list(", 5);
    AppendSize(&ds, lo);
    Tcl_DStringAppend(&ds, ":", 1);
    if (hi < 0) {
	Tcl_DStringAppend(&ds, "Inf", 3);
    } else {
	AppendSize(&ds, hi);
    }
    Tcl_DStringAppend(&ds, ")<", 2);
    Tcl_DStringAppend(&ds, elem->name, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ">", 1);
    tp = Intern(d, &ds, TCLT_LIST, elem, &isNew);
    if (isNew) {
	tp->arity = -1;
	tp->lenRange = 1;
	tp->lenMin = lo;
	tp->lenMax = hi;
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/*
 * v17g : le nombre d'éléments n convient-il à la liste tp ? list(N) :
 * exactement N ; list(LO:HI) : entre les deux. Sinon le message.
 */
int
TclTypeListLenCheck(Tcl_Interp *interp, const TclType *tp, Tcl_Size n)
{
    if (tp == NULL || tp->kind != TCLT_LIST) {
	return TCL_OK;
    }
    if (tp->arity >= 0 && n != tp->arity) {
	ERR(interp, "LIST", "%s needs exactly %" TCL_SIZE_MODIFIER
		"d elements but got %" TCL_SIZE_MODIFIER "d", tp->name,
		tp->arity, n);
	return TCL_ERROR;
    }
    if (tp->lenRange && (n < tp->lenMin
	    || (tp->lenMax >= 0 && n > tp->lenMax))) {
	if (tp->lenMax < 0) {
	    ERR(interp, "LIST", "%s needs at least %" TCL_SIZE_MODIFIER
		    "d element%s but got %" TCL_SIZE_MODIFIER "d", tp->name,
		    tp->lenMin, tp->lenMin == 1 ? "" : "s", n);
	} else {
	    ERR(interp, "LIST", "%s needs %" TCL_SIZE_MODIFIER "d to %"
		    TCL_SIZE_MODIFIER "d elements but got %" TCL_SIZE_MODIFIER
		    "d", tp->name, tp->lenMin, tp->lenMax, n);
	}
	return TCL_ERROR;
    }
    return TCL_OK;
}

/* list(PRÉFIXE).T, list($expr).T : une liste ordinaire dont le nombre
 * d'éléments est lu dans le fichier. Mêmes valeurs que list.T (binBase). */
TclType *
TclTypesMakeListDyn(TypeData *d, TclType *elem, TclBinDyn *dyn)
{
    Tcl_DString ds;
    TclType *tp, *base = TclTypesMakeListN(d, elem, -1);
    int isNew;

    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, "list(", TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, dyn->kind == TCLDYN_PREFIX ? dyn->pre->name
	    : dyn->expr, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ")<", 2);
    Tcl_DStringAppend(&ds, elem->name, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ">", 1);
    tp = Intern(d, &ds, TCLT_LIST, elem, &isNew);
    if (isNew) {
	tp->arity = -1;
	tp->binDyn = dyn;
	tp->binBase = base;
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/* at(EXPR).T : la valeur de type T est située à la position EXPR du fichier
 * (depuis le début de la valeur lue), et non à la suite du champ précédent.
 * Mêmes valeurs que T (binBase). */
TclType *
TclTypesMakeAt(TypeData *d, TclType *elem, const char *expr)
{
    Tcl_DString ds;
    Tcl_HashEntry *hPtr;
    TclType *tp;
    int isNew;

    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, "at(", 3);
    Tcl_DStringAppend(&ds, expr, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ").", 2);
    Tcl_DStringAppend(&ds, elem->name, TCL_AUTO_LENGTH);
    hPtr = Tcl_CreateHashEntry(&d->canon, Tcl_DStringValue(&ds), &isNew);
    if (isNew) {
	tp = NewType(d, elem->kind, Tcl_DStringValue(&ds));
	tp->nominal = elem->nominal;
	CopyInto(tp, elem);
	tp->refine = elem->refine;
	tp->binAt = TclTypesKeepText(d, expr, (Tcl_Size) strlen(expr));
	tp->binAtBody = elem;
	tp->binBase = (elem->binBase != NULL) ? elem->binBase : elem;
	Tcl_SetHashValue(hPtr, tp);
    } else {
	tp = (TclType *) Tcl_GetHashValue(hPtr);
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/* *(ORIGINE,REPR ?,null=V?).T : la valeur de type T est désignée par l'entier
 * REPR, compté depuis ORIGINE. Mêmes valeurs que T (binBase). Si T est une
 * somme {T}some, {unit}none, un lien nul vaut none. */
TclType *
TclTypesMakeLink(Tcl_Interp *interp, TypeData *d, TclType *elem,
	TclBinLink *link)
{
    Tcl_DString ds;
    Tcl_HashEntry *hPtr;
    TclType *tp;
    int isNew;

    (void) interp;
    link->target = elem;
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, "*(", 2);
    Tcl_DStringAppend(&ds, link->origin, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ",", 1);
    Tcl_DStringAppend(&ds, link->repr->name, TCL_AUTO_LENGTH);
    if (link->nullVal != NULL) {
	Tcl_DStringAppend(&ds, ",null=", 6);
	Tcl_DStringAppend(&ds, link->nullVal, TCL_AUTO_LENGTH);
    }
    if (link->opaque) {
	Tcl_DStringAppend(&ds, ",opaque", 7);
    }
    Tcl_DStringAppend(&ds, ").", 2);
    Tcl_DStringAppend(&ds, elem->name, TCL_AUTO_LENGTH);
    hPtr = Tcl_CreateHashEntry(&d->canon, Tcl_DStringValue(&ds), &isNew);
    if (isNew) {
	tp = NewType(d, elem->kind, Tcl_DStringValue(&ds));
	tp->nominal = elem->nominal;
	CopyInto(tp, elem);
	tp->refine = elem->refine;
	tp->binLink = link;
	tp->binBase = (elem->binBase != NULL) ? elem->binBase : elem;
	Tcl_SetHashValue(hPtr, tp);
	{
	    /* FR : l'adresse d'un lien de frontière (type binary -linkdepth) :
	     *      la position absolue de la cible, annotée par ce type.
	     * EN : the address of a frontier link (type binary -linkdepth):
	     *      the target's absolute position, annotated with this type. */

	    Tcl_DString rs;
	    Tcl_HashEntry *rh;
	    int rNew;
	    TclType *rt;

	    Tcl_DStringInit(&rs);
	    Tcl_DStringAppend(&rs, "&", 1);
	    Tcl_DStringAppend(&rs, Tcl_DStringValue(&ds), TCL_AUTO_LENGTH);
	    rh = Tcl_CreateHashEntry(&d->canon, Tcl_DStringValue(&rs), &rNew);
	    if (rNew) {
		rt = NewType(d, TCLT_INT, Tcl_DStringValue(&rs));
		rt->nominal = 1;
		rt->under = d->tInt;
		rt->refOf = tp;
		Tcl_SetHashValue(rh, rt);
	    } else {
		rt = (TclType *) Tcl_GetHashValue(rh);
	    }
	    Tcl_DStringFree(&rs);
	    link->ref = rt;
	}
    } else {
	tp = (TclType *) Tcl_GetHashValue(hPtr);
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/* S($champ) : la somme S dont la variante est choisie par la valeur du champ
 * (déjà lu) du même produit ou d'un produit englobant. La variante est celle
 * dont le nom égale la valeur du champ ({int}1, {string}2 : étiquettes 1, 2). */
TclType *
TclTypesMakeTagged(Tcl_Interp *interp, TypeData *d, TclType *sum,
	const char *field, int isConst)
{
    Tcl_DString ds;
    Tcl_HashEntry *hPtr;
    TclType *tp;
    Tcl_Size i;
    int isNew;

    if (sum->kind != TCLT_SUM || sum->nfields == 0) {
	ERR(interp, "ARITY", "\"%s\": only a sum type can be chosen by a "
		"field value, as in %s($tag)", sum->name, sum->name);
	return NULL;
    }
    for (i = 0; i < sum->nfields; i++) {
	if (sum->fields[i].type == NULL) {
	    ERR(interp, "ARITY", "\"%s\" has a literal alternative: only a "
		    "sum whose variants all carry a value can be chosen by "
		    "a field", sum->name);
	    return NULL;
	}
    }
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, sum->name, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, isConst ? "(" : "($", isConst ? 1 : 2);
    Tcl_DStringAppend(&ds, field, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ")", 1);
    hPtr = Tcl_CreateHashEntry(&d->canon, Tcl_DStringValue(&ds), &isNew);
    if (isNew) {
	tp = NewType(d, TCLT_SUM, Tcl_DStringValue(&ds));
	tp->nominal = sum->nominal;
	CopyInto(tp, sum);
	if (isConst) {
	    /* binTag "=nom" : sélecteur constant (paramètre de type) */

	    Tcl_DString tag;

	    Tcl_DStringInit(&tag);
	    Tcl_DStringAppend(&tag, "=", 1);
	    Tcl_DStringAppend(&tag, field, TCL_AUTO_LENGTH);
	    tp->binTag = TclTypesKeepText(d, Tcl_DStringValue(&tag),
		    (Tcl_Size) Tcl_DStringLength(&tag));
	    Tcl_DStringFree(&tag);
	} else {
	    tp->binTag = TclTypesKeepText(d, field, (Tcl_Size) strlen(field));
	}
	tp->binBase = (sum->binBase != NULL) ? sum->binBase : sum;
	Tcl_SetHashValue(hPtr, tp);
    } else {
	tp = (TclType *) Tcl_GetHashValue(hPtr);
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/* dict.elem (keyed == 0) ou dict(clés).elem. Prend possession de keys. */
TclType *
TclTypesMakeDict(TypeData *d, TclType *elem, int keyed, TclDictKey *keys,
	Tcl_Size nkeys)
{
    Tcl_DString ds;
    TclType *tp;
    Tcl_Size i;
    int isNew;

    if (!keyed && elem == d->tString) {
	return d->tDict;
    }
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, "dict", TCL_AUTO_LENGTH);
    if (keyed) {
	Tcl_DStringAppend(&ds, "(", 1);
	for (i = 0; i < nkeys; i++) {
	    if (i > 0) {
		Tcl_DStringAppend(&ds, ",", 1);
	    }
	    Tcl_DStringAppend(&ds, "\"", 1);
	    Tcl_DStringAppend(&ds, Tcl_GetString(keys[i].name),
		    TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "\"", 1);
	    if (keys[i].optional) {
		Tcl_DStringAppend(&ds, "?", 1);
	    }
	    if (keys[i].defval != NULL) {
		Tcl_DStringAppend(&ds, "=\"", 2);
		Tcl_DStringAppend(&ds, Tcl_GetString(keys[i].defval),
			TCL_AUTO_LENGTH);
		Tcl_DStringAppend(&ds, "\"", 1);
	    }
	    if (keys[i].defcmd != NULL) {
		Tcl_DStringAppend(&ds, "=[", 2);
		Tcl_DStringAppend(&ds, Tcl_GetString(keys[i].defcmd),
			TCL_AUTO_LENGTH);
		Tcl_DStringAppend(&ds, "]", 1);
	    }
	}
	Tcl_DStringAppend(&ds, ")", 1);
    }
    Tcl_DStringAppend(&ds, "<", 1);
    Tcl_DStringAppend(&ds, elem->name, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ">", 1);
    tp = Intern(d, &ds, TCLT_DICT, elem, &isNew);
    if (isNew && keyed) {
	tp->keyed = 1;
	tp->keys = keys;
	tp->nkeys = nkeys;
    } else if (keys != NULL) {
	TclTypesFreeKeys(keys, nkeys);	/* type déjà interné : on garde le sien */
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/* var.T, var(typed).T : le nom d'une variable. */
TclType *
TclTypesMakeVar(TypeData *d, TclType *elem, int typed)
{
    Tcl_DString ds;
    TclType *tp;
    int isNew;

    if (!typed && elem == d->tString) {
	return d->tVar;
    }
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, typed ? "var(typed)<" : "var<", TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, elem->name, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ">", 1);
    tp = Intern(d, &ds, TCLT_VAR, elem, &isNew);
    if (isNew) {
	tp->varTyped = typed;
    }
    Tcl_DStringFree(&ds);
    return tp;
}

/* La clé est-elle admise par ce dictionnaire ? (Sans contrainte : oui.) */
int
TclTypeDictKeyAllowed(const TclType *tp, const char *key)
{
    Tcl_Size i;

    if (!tp->keyed) {
	return 1;
    }
    for (i = 0; i < tp->nkeys; i++) {
	if (strcmp(Tcl_GetString(tp->keys[i].name), key) == 0) {
	    return 1;
	}
    }
    return 0;
}

TclType *
TclTypeListOf(Tcl_Interp *interp, TclType *elem)
{
    /* list.T est interné une fois pour toutes (la table des types le garde
     * aussi longtemps que T) : le pointeur se garde dans T */
    if (elem->listOf == NULL) {
	elem->listOf = TclTypesMakeList(GetData(interp), elem);
    }
    return elem->listOf;
}

/* --------------------------------------------------------------------
 * Inclusion : a est inclus dans b si toute valeur valide comme a l'est
 * aussi comme b (structurel, les noms nominaux sont ignorés : il s'agit
 * de la validité des CHAÎNES). Conservateur : 0 en cas de doute.
 * -------------------------------------------------------------------- */

static int IncludesD(const TclType *a, const TclType *b, int depth);

static int
LiteralFits(Tcl_Obj *literal, const TclType *tp)
{
    return TclTypeValidate(NULL, tp, literal, -1, NULL) == TCL_OK;
}

/* Les tailles lo..hi (hi < 0 : illimité) sont-elles toutes égales à l'arité de b ?
 * (Un type qui n'a qu'une taille possible est de la forme lo == hi.) */
static int
ArityWithin(Tcl_Size lo, Tcl_Size hi, const TclType *b)
{
    if (b->arity < 0 && !b->lenRange) {
	return 1;
    }
    if (b->lenRange) {		/* v17g : list(LO:HI) */
	return lo >= b->lenMin && (b->lenMax < 0
		|| (hi >= 0 && hi <= b->lenMax));
    }
    return lo == b->arity && hi == b->arity;
}

/* Clés : tout dictionnaire admis par a l'est-il par b ? */
static int
KeysWithin(const TclType *a, const TclType *b)
{
    Tcl_Size i, j;

    if (!b->keyed) {
	return 1;
    }
    if (!a->keyed) {
	return 0;
    }
    for (i = 0; i < a->nkeys; i++) {
	if (!TclTypeDictKeyAllowed(b, Tcl_GetString(a->keys[i].name))) {
	    return 0;
	}
    }
    for (i = 0; i < b->nkeys; i++) {
	if (b->keys[i].optional) {
	    continue;
	}
	/* une clé obligatoire pour b doit l'être aussi pour a */
	for (j = 0; j < a->nkeys; j++) {
	    if (!a->keys[j].optional && strcmp(Tcl_GetString(a->keys[j].name),
		    Tcl_GetString(b->keys[i].name)) == 0) {
		break;
	    }
	}
	if (j == a->nkeys) {
	    return 0;
	}
    }
    return 1;
}

static int VariantIncludes(const TclTypeField *fa, const TclTypeField *fb);

static int
VariantIncludesType(const TclTypeField *fa, const TclType *b, int depth)
{
    if (fa->type == NULL) {
	return LiteralFits(fa->literal, b);
    }
    return IncludesD(fa->type, b, depth + 1);
}

static int
IncludesD(const TclType *a, const TclType *b, int depth)
{
    Tcl_Size i;

    if (a == b) {
	return 1;
    }
    if (depth > 16) {
	return 0;
    }
    if (b->kind == TCLT_STRING) {
	return 1;
    }
    if (a->variantOf != NULL && a->variantOf == b) {
	return 1;			/* v18b : S/v dans S */
    }
    if (a->kind == TCLT_SUM) {
	for (i = 0; i < a->nfields; i++) {
	    if (a->variantOf != NULL && i != a->variantIdx) {
		continue;		/* v18b : la seule variante de S/v */
	    }
	    if (a->variantOf != NULL && b->variantOf == a->variantOf) {
		if (b->variantIdx != i) {
		    return 0;
		}
		if (!VariantIncludes(&a->fields[i], &b->fields[i])
			&& a->fields[i].type != b->fields[i].type) {
		    return 0;
		}
		continue;
	    }
	    if (!VariantIncludesType(&a->fields[i], b, depth)) {
		return 0;
	    }
	}
	return 1;
    }
    if (b->kind == TCLT_SUM) {
	for (i = 0; i < b->nfields; i++) {
	    if (b->variantOf != NULL && i != b->variantIdx) {
		continue;
	    }
	    if (b->fields[i].type != NULL
		    && IncludesD(a, b->fields[i].type, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    }
    switch (b->kind) {
    case TCLT_INT:
	return a->kind == TCLT_INT;
    case TCLT_DOUBLE:
	return a->kind == TCLT_INT || a->kind == TCLT_DOUBLE;
    case TCLT_LIST:
	switch (a->kind) {
	case TCLT_LIST:
	    return IncludesD(a->elem, b->elem, depth + 1)
		    && ArityWithin(a->lenRange ? a->lenMin : a->arity < 0 ? 0
			    : a->arity, a->lenRange ? a->lenMax : a->arity, b);
	case TCLT_INT:
	case TCLT_DOUBLE:
	    /* un scalaire est une liste d'un élément */
	    return IncludesD(a, b->elem, depth + 1) && ArityWithin(1, 1, b);
	case TCLT_DICT: {
	    /* un dictionnaire est une liste de 2n éléments */
	    Tcl_Size req = 0;

	    for (i = 0; i < a->nkeys; i++) {
		req += a->keys[i].optional ? 0 : 1;
	    }
	    return IncludesD(a->key, b->elem, depth + 1)
		    && IncludesD(a->elem, b->elem, depth + 1)
		    && ArityWithin(2 * req, a->keyed ? 2 * a->nkeys : -1, b);
	}
	case TCLT_PRODUCT:
	    for (i = 0; i < a->nfields; i++) {
		if (!IncludesD(a->fields[i].type, b->elem, depth + 1)) {
		    return 0;
		}
	    }
	    return ArityWithin(a->nfields, a->nfields, b);
	default:
	    return 0;
	}
    case TCLT_VAR:
	/* invariant : écrire dans la variable suppose le même T */
	return a->kind == TCLT_VAR && a->elem == b->elem
		&& (a->varTyped || !b->varTyped);
    case TCLT_DICT:
	return a->kind == TCLT_DICT
		&& IncludesD(a->elem, b->elem, depth + 1) && KeysWithin(a, b);
    case TCLT_PRODUCT:
	if (a->kind != TCLT_PRODUCT || a->nfields != b->nfields) {
	    return 0;
	}
	for (i = 0; i < a->nfields; i++) {
	    if (strcmp(Tcl_GetString(a->fields[i].name),
		    Tcl_GetString(b->fields[i].name)) != 0
		    || !IncludesD(a->fields[i].type, b->fields[i].type,
			    depth + 1)) {
		return 0;
	    }
	}
	return 1;
    default:
	return 0;
    }
}

int
TclTypeIncludes(const TclType *a, const TclType *b)
{
    return IncludesD(a, b, 0);
}

static int
VariantIncludes(const TclTypeField *fa, const TclTypeField *fb)
{
    if (fa->type == NULL && fb->type == NULL) {
	return strcmp(Tcl_GetString(fa->literal),
		Tcl_GetString(fb->literal)) == 0;
    }
    if (fa->type == NULL) {
	return LiteralFits(fa->literal, fb->type);
    }
    if (fb->type == NULL) {
	return 0;
    }
    return IncludesD(fa->type, fb->type, 0);
}

/* Type commun de deux types (collecte hétérogène, §10) : le plus petit
 * qui contient les deux par inclusion, à défaut string. */
TclType *
TclTypeCommon(Tcl_Interp *interp, TclType *a, TclType *b)
{
    if (a == b) {
	return a;
    }
    if (TclTypeIncludes(a, b)) {
	return b;
    }
    if (TclTypeIncludes(b, a)) {
	return a;
    }
    return GetData(interp)->tString;
}

/* --------------------------------------------------------------------
 * Validation
 * -------------------------------------------------------------------- */

/*
 * Types int(u,n), int(s,n) : l'entier tient-il sur bits bits ?
 */

static int
BinIntFits(
    mp_int *big,
    int bits,
    int isSigned)
{
    mp_int lim;
    int ok = 0;

    if (!isSigned) {
	return !mp_isneg(big) && mp_count_bits(big) <= bits;
    }
    if (!mp_isneg(big)) {
	return mp_count_bits(big) <= bits - 1;
    }
    /* négatif : |v| <= 2^(bits-1) */
    if (mp_init_u64(&lim, 1) != MP_OKAY) {
	return 0;
    }
    if (mp_mul_2d(&lim, bits - 1, &lim) == MP_OKAY) {
	ok = (mp_cmp_mag(big, &lim) != MP_GT);
    }
    mp_clear(&lim);
    return ok;
}

/*
 * Types string(enc,N), string(enc,z), string(raw,N) : contrôle d'une chaîne.
 * Le texte doit s'encoder sans perte dans l'encodage du type (ni caractère
 * inexistant, ni NUL) et tenir dans N octets pour une taille fixe.
 */

static int
BinStringValid(
    Tcl_Interp *interp,
    const TclType *tp,
    Tcl_Obj *value)
{
    Tcl_Size len, i, nchars;
    const char *s = Tcl_GetStringFromObj(value, &len);

    if (strstr(s, "\xC0\x80") != NULL && tp->binKind != TCLBIN_BYTES) {
	ERR(interp, "BIN", "value for %s cannot contain a NUL character",
		tp->name);
	return TCL_ERROR;
    }
    if (tp->binKind == TCLBIN_BYTES) {
	nchars = Tcl_GetCharLength(value);
	if (tp->binDyn == NULL && nchars != tp->binSize) {
	    ERR(interp, "BIN", "%s needs exactly %" TCL_SIZE_MODIFIER "d "
		    "bytes but got %" TCL_SIZE_MODIFIER "d", tp->name,
		    tp->binSize, nchars);
	    return TCL_ERROR;
	}
	for (i = 0; i < len; ) {
	    int ch;

	    i += Tcl_UtfToUniChar(s + i, &ch);
	    if (ch > 255) {
		ERR(interp, "BIN", "%s holds bytes: character U+%04X is "
			"above 255", tp->name, ch);
		return TCL_ERROR;
	    }
	}
    } else if (tp->binEnc != NULL) {
	Tcl_Encoding enc = Tcl_GetEncoding(NULL, tp->binEnc);
	Tcl_DString ds;
	Tcl_Size loc = 0, size;
	int rc;

	if (enc == NULL) {
	    ERR(interp, "BIN", "encoding \"%s\" is not available",
		    tp->binEnc);
	    return TCL_ERROR;
	}
	Tcl_DStringInit(&ds);
	rc = Tcl_UtfToExternalDStringEx(NULL, enc, s, len,
		TCL_ENCODING_PROFILE_STRICT, &ds, &loc);
	size = Tcl_DStringLength(&ds);
	Tcl_DStringFree(&ds);
	Tcl_FreeEncoding(enc);
	if (rc != TCL_OK) {
	    ERR(interp, "BIN", "text for %s cannot be encoded in %s (byte "
		    "%" TCL_SIZE_MODIFIER "d of its UTF-8 form)", tp->name,
		    tp->binEnc, loc);
	    return TCL_ERROR;
	}
	if (tp->binKind == TCLBIN_STR && tp->binDyn == NULL
		&& size > tp->binSize) {
	    ERR(interp, "BIN", "text for %s is %" TCL_SIZE_MODIFIER "d bytes "
		    "long in %s, the limit is %" TCL_SIZE_MODIFIER "d",
		    tp->name, size, tp->binEnc, tp->binSize);
	    return TCL_ERROR;
	}
    }
    return TCL_OK;
}

static int
IsIntegerValue(Tcl_Obj *v)
{
    void *clientData;
    int type;

    if (Tcl_GetNumberFromObj(NULL, v, &clientData, &type) != TCL_OK) {
	return 0;
    }
    return type == TCL_NUMBER_INT || type == TCL_NUMBER_BIG;
}

/* --------------------------------------------------------------------
 * bitarray(n, ordre) : lecture et écriture de bits dans un entier
 * (positions comptées depuis le poids faible, 0 = bit de droite).
 * -------------------------------------------------------------------- */

/* Les opérations mp_* échouent seulement faute de mémoire. */
#define MPOK(call) \
    do { \
	if ((call) != MP_OKAY) { \
	    Tcl_Panic("out of memory in bitarray operation"); \
	} \
    } while (0)

/* (value >> lo) mod 2^len, entier non négatif. */
int
TclBitsGet(
    Tcl_Interp *interp,
    Tcl_Obj *value,
    Tcl_Size lo,
    Tcl_Size len,
    Tcl_Obj **resultPtr)
{
    mp_int big, q, r;
    void *cd;
    int nt;
    Tcl_Obj *content = TCL_ANNOT_CONTENT(value);

    /*
     * 23/11 : sans copie, quand on lit au plus 64 bits d'un entier >= 0 :
     * la représentation est lue sur place (Tcl_GetNumberFromObj ne copie
     * pas les chiffres). Avant : une copie du grand entier par lecture,
     * O(n) pour un bit.
     */
    if (len <= 64 && lo >= 0
	    && Tcl_GetNumberFromObj(NULL, content, &cd, &nt) == TCL_OK) {
	if (nt == TCL_NUMBER_INT) {
	    Tcl_WideInt w = *(Tcl_WideInt *) cd;

	    if (w >= 0) {
		Tcl_WideUInt u = (lo >= 64) ? 0 : ((Tcl_WideUInt) w >> lo);

		if (len < 64) {
		    u &= (((Tcl_WideUInt) 1 << len) - 1);
		}
		*resultPtr = (u > (Tcl_WideUInt) WIDE_MAX)
			? NULL : Tcl_NewWideIntObj((Tcl_WideInt) u);
		if (*resultPtr != NULL) {
		    return TCL_OK;
		}
	    }
	} else if (nt == TCL_NUMBER_BIG && !mp_isneg((mp_int *) cd)) {
	    const mp_int *bp = (const mp_int *) cd;
	    Tcl_WideUInt u = 0;
	    Tcl_Size k;

	    for (k = 0; k < len; k++) {
		Tcl_Size pos = lo + k, d = pos / MP_DIGIT_BIT;

		if (d < bp->used
			&& ((bp->dp[d] >> (pos % MP_DIGIT_BIT)) & 1)) {
		    u |= (Tcl_WideUInt) 1 << k;
		}
	    }
	    if (u <= (Tcl_WideUInt) WIDE_MAX) {
		*resultPtr = Tcl_NewWideIntObj((Tcl_WideInt) u);
		return TCL_OK;
	    }
	}
    }
    if (Tcl_GetBignumFromObj(interp, content, &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    MPOK(mp_init(&q));
    MPOK(mp_init(&r));
    MPOK(mp_div_2d(&big, (int) lo, &q, NULL));
    MPOK(mp_mod_2d(&q, (int) len, &r));
    mp_clear(&big);
    mp_clear(&q);
    *resultPtr = Tcl_NewBignumObj(&r);	/* r est repris */
    return TCL_OK;
}

/* value avec les len bits à partir de lo remplacés par bits (0 <= bits <
 * 2^len, sinon erreur). */
int
TclBitsPut(
    Tcl_Interp *interp,
    Tcl_Obj *value,
    Tcl_Size lo,
    Tcl_Size len,
    Tcl_Obj *bits,
    Tcl_Obj **resultPtr)
{
    mp_int big, nb, cur, tmp, res;
    int fits;

    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(value), &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(bits), &nb)
	    != TCL_OK) {
	mp_clear(&big);
	return TCL_ERROR;
    }
    fits = !mp_isneg(&nb) && (Tcl_Size) mp_count_bits(&nb) <= len;
    if (!fits) {
	ERR(interp, "BITS", "value \"%s\" does not fit in %" TCL_SIZE_MODIFIER
		"d bit%s", Tcl_GetString(bits), len, (len == 1) ? "" : "s");
	mp_clear(&big);
	mp_clear(&nb);
	return TCL_ERROR;
    }
    MPOK(mp_init(&cur));
    MPOK(mp_init(&tmp));
    MPOK(mp_init(&res));
    MPOK(mp_div_2d(&big, (int) lo, &tmp, NULL));
    MPOK(mp_mod_2d(&tmp, (int) len, &cur));		/* anciens bits */
    MPOK(mp_mul_2d(&cur, (int) lo, &tmp));		/* ... à leur place */
    MPOK(mp_sub(&big, &tmp, &res));			/* effacés */
    MPOK(mp_mul_2d(&nb, (int) lo, &tmp));		/* nouveaux bits à leur place */
    MPOK(mp_add(&res, &tmp, &cur));
    mp_clear(&big);
    mp_clear(&nb);
    mp_clear(&tmp);
    mp_clear(&res);
    *resultPtr = Tcl_NewBignumObj(&cur);	/* cur est repris */
    return TCL_OK;
}

/*
 * 23/11 : écrire UN bit sur place, dans un grand entier que personne
 * d'autre ne tient (la variable d'un bitarray). WIDTHDIGITS : la taille
 * visée (les chiffres de la largeur du bitarray), pour ne pas réallouer à
 * chaque bit plus haut. Rend 0 si ce n'est pas possible (l'appelant prend
 * alors le chemin ordinaire, qui copie).
 */
int
TclBitsSetInPlace(
    Tcl_Obj *v,
    Tcl_Size lo,
    int bit,
    Tcl_Size widthDigits)
{
    mp_int big, *bp;
    int payload;
    Tcl_Size d, k;

    if (v->typePtr != &tclBignumType || Tcl_IsShared(v) || lo < 0) {
	return 0;
    }
    payload = (int) PTR2INT(v->internalRep.twoPtrValue.ptr2);
    if (payload == -1) {
	bp = (mp_int *) v->internalRep.twoPtrValue.ptr1;
    } else {
	TclUnpackBignum(v, big);
	bp = &big;
    }
    if (mp_isneg(bp)) {
	return 0;
    }
    d = lo / MP_DIGIT_BIT;
    if (bit) {
	if (d >= bp->alloc) {
	    Tcl_Size want = d + 1;

	    if (want < 2 * (Tcl_Size) bp->alloc) {
		want = 2 * (Tcl_Size) bp->alloc;
	    }
	    if (widthDigits > d && want > widthDigits) {
		want = widthDigits;
	    }
	    if (want > INT_MAX || mp_grow(bp, (int) want) != MP_OKAY) {
		return 0;
	    }
	}
	for (k = bp->used; k <= d; k++) {
	    bp->dp[k] = 0;
	}
	if (d >= bp->used) {
	    bp->used = (int) d + 1;
	}
	bp->dp[d] |= (mp_digit) 1 << (lo % MP_DIGIT_BIT);
	bp->sign = MP_ZPOS;
    } else if (d < bp->used) {
	bp->dp[d] &= ~((mp_digit) 1 << (lo % MP_DIGIT_BIT));
	while (bp->used > 0 && bp->dp[bp->used - 1] == 0) {
	    bp->used--;
	}
	if (bp->used == 0) {
	    bp->sign = MP_ZPOS;
	}
    }
    if (payload != -1) {
	/* la forme rangée dans l'objet (chiffres, taille) a pu changer */
	TclSetBignumInternalRep(v, bp);
    }
    TclInvalidateStringRep(v);
    return 1;
}

/*
 * 23/11 : les bits lo, lo+step, ... (count bits ; step peut être négatif,
 * pour msb0) mis à BIT, sur place, comme TclBitsSetInPlace. 0 si ce n'est
 * pas possible (rien n'a alors été écrit).
 */
int
TclBitsFillStride(
    Tcl_Obj *v,
    Tcl_Size lo,
    Tcl_Size step,
    Tcl_Size count,
    int bit,
    Tcl_Size widthDigits)
{
    mp_int big, *bp;
    int payload;
    Tcl_Size k, pos, top, bot, d;

    if (v->typePtr != &tclBignumType || Tcl_IsShared(v) || count <= 0) {
	return count == 0 && v->typePtr == &tclBignumType;
    }
    top = (step >= 0) ? lo + (count - 1) * step : lo;
    bot = (step >= 0) ? lo : lo + (count - 1) * step;
    if (bot < 0) {
	return 0;
    }
    payload = (int) PTR2INT(v->internalRep.twoPtrValue.ptr2);
    if (payload == -1) {
	bp = (mp_int *) v->internalRep.twoPtrValue.ptr1;
    } else {
	TclUnpackBignum(v, big);
	bp = &big;
    }
    if (mp_isneg(bp)) {
	return 0;
    }
    if (bit) {
	d = top / MP_DIGIT_BIT;
	if (d >= bp->alloc) {
	    Tcl_Size want = d + 1;

	    if (widthDigits > want) {
		want = widthDigits;
	    }
	    if (want > INT_MAX || mp_grow(bp, (int) want) != MP_OKAY) {
		return 0;
	    }
	}
	for (k = bp->used; k <= d; k++) {
	    bp->dp[k] = 0;
	}
	if (d >= bp->used) {
	    bp->used = (int) d + 1;
	}
	for (k = 0, pos = lo; k < count; k++, pos += step) {
	    bp->dp[pos / MP_DIGIT_BIT] |= (mp_digit) 1 << (pos % MP_DIGIT_BIT);
	}
	bp->sign = MP_ZPOS;
    } else {
	for (k = 0, pos = lo; k < count; k++, pos += step) {
	    if (pos / MP_DIGIT_BIT < bp->used) {
		bp->dp[pos / MP_DIGIT_BIT]
			&= ~((mp_digit) 1 << (pos % MP_DIGIT_BIT));
	    }
	}
	while (bp->used > 0 && bp->dp[bp->used - 1] == 0) {
	    bp->used--;
	}
	if (bp->used == 0) {
	    bp->sign = MP_ZPOS;
	}
    }
    if (payload != -1) {
	TclSetBignumInternalRep(v, bp);
    }
    TclInvalidateStringRep(v);
    return 1;
}

/*
 * 23/11 : les bits lo, lo+step, ... (count bits) recueillis en un entier :
 * le k-ième va en position k, ou count-1-k si REVERSE (msb0).
 */
int
TclBitsGather(
    Tcl_Interp *interp,
    Tcl_Obj *value,
    Tcl_Size lo,
    Tcl_Size step,
    Tcl_Size count,
    int reverse,
    Tcl_Obj **resultPtr)
{
    mp_int big, res;
    Tcl_Size k, pos, q;

    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(value), &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (mp_isneg(&big) || count > (Tcl_Size) INT_MAX - MP_DIGIT_BIT
	    || mp_init_size(&res, (int) (count / MP_DIGIT_BIT + 1))
	    != MP_OKAY) {
	mp_clear(&big);
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "bits of a negative or too large value", -1));
	}
	return TCL_ERROR;
    }
    res.used = (int) (count / MP_DIGIT_BIT + 1);
    for (k = 0; k < res.used; k++) {
	res.dp[k] = 0;
    }
    for (k = 0, pos = lo; k < count; k++, pos += step) {
	if (pos >= 0 && pos / MP_DIGIT_BIT < big.used
		&& (big.dp[pos / MP_DIGIT_BIT] >> (pos % MP_DIGIT_BIT)) & 1) {
	    q = reverse ? count - 1 - k : k;
	    res.dp[q / MP_DIGIT_BIT] |= (mp_digit) 1 << (q % MP_DIGIT_BIT);
	}
    }
    mp_clamp(&res);
    mp_clear(&big);
    *resultPtr = Tcl_NewBignumObj(&res);
    return TCL_OK;
}

/*
 * 23/11 : écrire les bits lo, lo+step, ... (count) de VALUE : tous à FILL
 * (PATTERN NULL), ou le k-ième au bit k de PATTERN (count-1-k si REVERSE).
 * *resultPtr : un entier neuf.
 */
int
TclBitsPutStride(
    Tcl_Interp *interp,
    Tcl_Obj *value,
    Tcl_Size lo,
    Tcl_Size step,
    Tcl_Size count,
    int reverse,
    Tcl_Obj *pattern,
    int fill,
    Tcl_Size widthDigits,
    Tcl_Obj **resultPtr)
{
    Tcl_Obj *nv = TclBitsNewWorkObj(value, widthDigits);
    mp_int pat;
    Tcl_Size k, q;

    if (nv == NULL) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "bits of a negative or too large value", -1));
	}
	return TCL_ERROR;
    }
    if (pattern == NULL) {
	TclBitsFillStride(nv, lo, step, count, fill, widthDigits);
	*resultPtr = nv;
	return TCL_OK;
    }
    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(pattern), &pat)
	    != TCL_OK) {
	Tcl_DecrRefCount(nv);
	return TCL_ERROR;
    }
    if (mp_isneg(&pat)) {
	mp_clear(&pat);
	Tcl_DecrRefCount(nv);
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"bits of a negative value", -1));
	return TCL_ERROR;
    }
    for (k = 0; k < count; k++) {
	int bit;

	q = reverse ? count - 1 - k : k;
	bit = q / MP_DIGIT_BIT < pat.used
		&& ((pat.dp[q / MP_DIGIT_BIT] >> (q % MP_DIGIT_BIT)) & 1);
	TclBitsSetInPlace(nv, lo + k * step, bit, widthDigits);
    }
    mp_clear(&pat);
    *resultPtr = nv;
    return TCL_OK;
}

/*
 * 23/11 : un contenu neuf pour l'écriture sur place : un grand entier (même
 * petit : il ne sera pas ramené à un entier machine), à la taille visée.
 * NULL si la valeur n'est pas un entier >= 0.
 */
Tcl_Obj *
TclBitsNewWorkObj(
    Tcl_Obj *value,
    Tcl_Size widthDigits)
{
    mp_int big;
    Tcl_Obj *o;

    if (Tcl_GetBignumFromObj(NULL, TCL_ANNOT_CONTENT(value), &big)
	    != TCL_OK) {
	return NULL;
    }
    if (mp_isneg(&big) || widthDigits > 0x7FFF
	    || (widthDigits > big.alloc
		&& mp_grow(&big, (int) widthDigits) != MP_OKAY)) {
	mp_clear(&big);
	return NULL;
    }
    o = Tcl_NewObj();
    TclInvalidateStringRep(o);
    TclSetBignumInternalRep(o, &big);
    return o;
}

/* popcount(x) : nombre de bits à 1 d'un entier >= 0. */
static int
PopcountCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[])
{
    mp_int big, q;
    Tcl_WideInt count = 0;
    void *cd;
    int nt;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "value");
	return TCL_ERROR;
    }
    /* 23/11 : sans copie ni divisions (avant : O(n²) pour n bits) */
    if (Tcl_GetNumberFromObj(NULL, TCL_ANNOT_CONTENT(objv[1]), &cd, &nt)
	    == TCL_OK && (nt == TCL_NUMBER_INT || nt == TCL_NUMBER_BIG)) {
	if (nt == TCL_NUMBER_INT && *(Tcl_WideInt *) cd >= 0) {
	    Tcl_WideUInt w = (Tcl_WideUInt) *(Tcl_WideInt *) cd;

	    while (w != 0) {
		w &= w - 1;
		count++;
	    }
	    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(count));
	    return TCL_OK;
	}
	if (nt == TCL_NUMBER_BIG && !mp_isneg((mp_int *) cd)) {
	    const mp_int *bp = (const mp_int *) cd;
	    int k;

	    for (k = 0; k < bp->used; k++) {
		mp_digit w = bp->dp[k];

		while (w != 0) {
		    w &= w - 1;
		    count++;
		}
	    }
	    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(count));
	    return TCL_OK;
	}
    }
    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(objv[1]), &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (mp_isneg(&big)) {
	mp_clear(&big);
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"popcount needs a non-negative integer", TCL_AUTO_LENGTH));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "BITS", (char *) NULL);
	return TCL_ERROR;
    }
    MPOK(mp_init(&q));
    while (!mp_iszero(&big)) {
	mp_int r;
	Tcl_WideUInt w;

	MPOK(mp_init(&r));
	MPOK(mp_mod_2d(&big, 64, &r));
	w = mp_get_mag_u64(&r);
	mp_clear(&r);
	while (w != 0) {
	    w &= w - 1;
	    count++;
	}
	MPOK(mp_div_2d(&big, 64, &q, NULL));
	mp_exch(&big, &q);
    }
    mp_clear(&big);
    mp_clear(&q);
    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(count));
    return TCL_OK;
}

/* bitlen(x) : largeur d'un bitarray, sinon nombre de bits de |x|. */
static int
BitlenCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[])
{
    mp_int big;
    TclType *tp = NULL;
    Tcl_WideInt n;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "value");
	return TCL_ERROR;
    }
    if (TclAnnotInfo(objv[1], NULL, &tp, NULL, NULL) == 1
	    && tp->bitWidth > 0) {
	Tcl_SetObjResult(interp, Tcl_NewWideIntObj(tp->bitWidth));
	return TCL_OK;
    }
    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(objv[1]), &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    n = mp_count_bits(&big);
    mp_clear(&big);
    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(n));
    return TCL_OK;
}

/*
 * Garde contre la régression infinie : avec un type récursif comme
 * {int}leaf, {list.tree}node, la valeur "x" est une liste d'UN élément, qui
 * est "x" lui-même, et la validation redescendrait sans fin. Si le même
 * (type, texte) est déjà en cours de validation plus haut, la valeur n'a pas
 * de décomposition finie : on la refuse.
 */

typedef struct ValGuard {
    const TclType *tp;
    Tcl_Obj *value;
    const struct ValGuard *up;
} ValGuard;

static int ValidateG(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value,
	int variantHint, int *variantOut, const ValGuard *up);
static int PredCheck(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value);

static int
VariantAccepts(const TclTypeField *f, Tcl_Obj *v, const ValGuard *up)
{
    if (f->type == NULL) {
	return strcmp(Tcl_GetString(f->literal), Tcl_GetString(v)) == 0;
    }
    return ValidateG(NULL, f->type, v, -1, NULL, up) == TCL_OK;
}

/*
 * Valide la valeur "value" (contenu, jamais une valeur annotée) contre tp.
 * Somme : variantHint >= 0 impose la variante ; sinon la première variante
 * qui accepte est retenue, et c'est une erreur si une variante suivante
 * qui accepte aussi n'inclut pas la première (balise nécessaire).
 */
static int CanonDisjoint(const TclType *a, const TclType *b);	/* v17b */

int
TclTypeValidate(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value,
	int variantHint, int *variantOut)
{
    return ValidateG(interp, tp, value, variantHint, variantOut, NULL);
}

/* Variante d'une partie rangée (annotée, ou déduite de son contenu), ou -1. */
int
TclTypeSumCurrent(const TclType *tp, Tcl_Obj *part)
{
    TclType *ownTp = NULL;
    int own = -1, got = -1;

    if (tp == NULL || tp->kind != TCLT_SUM || part == NULL) {
	return -1;
    }
    if (TclAnnotInfo(part, NULL, &ownTp, &own, NULL) == 1 && ownTp == tp) {
	return own;
    }
    if (ValidateG(NULL, tp, TCL_ANNOT_CONTENT(part), -1, &got, NULL)
	    != TCL_OK) {
	return -1;
    }
    return got;
}

/*
 * Somme : le contenu seul (sans balise) redonne-t-il la variante v ? Non
 * quand plusieurs variantes également strictes l'acceptent, ou quand une
 * balise a choisi une variante moins stricte que celle qu'on déduirait.
 * Une partie de liste ou de produit garde alors son annotation.
 */
int
TclTypeSumNeedsTag(const TclType *tp, Tcl_Obj *content, int v)
{
    int got = -1;

    if (tp == NULL || tp->kind != TCLT_SUM || v < 0
	    || (tp->binTag != NULL && tp->binTag[0] == '=') || TclSumTagged(tp)) {
	return 0;			/* v16w : la valeur dit sa variante */
    }
    if (ValidateG(NULL, tp, TCL_ANNOT_CONTENT(content), -1, &got, NULL)
	    != TCL_OK) {
	return 1;
    }
    return got != v;
}

/*
 * v16w : la valeur V d'une somme balisée (",") écrit sa variante. Une
 * variante littérale : V est le littéral. Une variante typée : V est la
 * liste {nom charge}. TclSumDecode rend la variante (et la charge, empruntée
 * à V, NULL pour un littéral), ou -1 si V n'a pas cette forme.
 */
int
TclSumDecode(const TclType *tp, Tcl_Obj *v, Tcl_Obj **payloadPtr)
{
    Tcl_Size i, n, len;
    Tcl_Obj **ev;
    const char *str, *nm;

    if (payloadPtr != NULL) {
	*payloadPtr = NULL;
    }
    v = TCL_ANNOT_CONTENT(v);
    str = Tcl_GetStringFromObj(v, &len);
    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type == NULL && tp->fields[i].literal != NULL
		&& strcmp(Tcl_GetString(tp->fields[i].literal), str) == 0) {
	    return (int) i;
	}
    }
    if (len == 0 || TclListObjGetElements(NULL, v, &n, &ev) != TCL_OK
	    || n != 2) {
	return -1;
    }
    nm = Tcl_GetString(ev[0]);
    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type != NULL && tp->fields[i].name != NULL
		&& strcmp(Tcl_GetString(tp->fields[i].name), nm) == 0) {
	    if (payloadPtr != NULL) {
		*payloadPtr = ev[1];
	    }
	    return (int) i;
	}
    }
    return -1;
}

/* La valeur V (neuve, refcount 0) de la variante v d'une somme balisée, de
 * charge payload (ignorée pour un littéral). */
Tcl_Obj *
TclSumMake(const TclType *tp, int v, Tcl_Obj *payload)
{
    Tcl_Obj *pair[2];

    if (tp->fields[v].type == NULL) {
	return Tcl_DuplicateObj(tp->fields[v].literal);
    }
    pair[0] = tp->fields[v].name;
    pair[1] = (payload != NULL) ? payload : Tcl_NewObj();
    return Tcl_NewListObj(2, pair);
}

/* Le message d'une valeur qui n'est pas de la forme d'une somme balisée. */
static void
SumFormError(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value)
{
    Tcl_Size i;
    Tcl_Obj *n0 = NULL;

    if (interp == NULL) {
	return;
    }
    /* l'exemple : la première variante qui accepterait cette valeur */
    for (i = 0; i < tp->nfields && n0 == NULL; i++) {
	if (tp->fields[i].type != NULL && tp->fields[i].name != NULL
		&& TclTypeValidate(NULL, tp->fields[i].type, value, -1, NULL)
		== TCL_OK) {
	    n0 = tp->fields[i].name;
	}
    }
    for (i = 0; i < tp->nfields && n0 == NULL; i++) {
	if (tp->fields[i].type != NULL) {
	    n0 = tp->fields[i].name;
	}
    }
    if (n0 != NULL) {
	Tcl_Obj *pair[2], *ex, *one, *vc;

	/* une copie : value peut n'avoir aucune référence, et les listes la
	 * libéreraient en partant */
	vc = Tcl_DuplicateObj(value);
	pair[0] = n0;
	pair[1] = vc;
	ex = Tcl_NewListObj(2, pair);
	one = Tcl_NewListObj(1, &vc);
	Tcl_IncrRefCount(ex);
	Tcl_IncrRefCount(one);
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("value \"%s\" names no variant "
		"of the sum %s: a value of a sum is the name of its variant, "
		"then its value, as {%s}, or {/%s}%s",
		Tcl_GetString(value), tp->name, Tcl_GetString(ex),
		Tcl_GetString(n0), Tcl_GetString(one)));
	Tcl_DecrRefCount(ex);
	Tcl_DecrRefCount(one);
    } else {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("value \"%s\" matches no "
		"variant of %s", Tcl_GetString(value), tp->name));
    }
    Tcl_SetErrorCode(interp, "TCL", "TYPE", "SUM", (char *) NULL);
}

static int
ValidateG(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value,
	int variantHint, int *variantOut, const ValGuard *up)
{
    Tcl_Obj *sumPayload = NULL;
    Tcl_Size i, n;
    Tcl_Obj **elems;
    double dbl;
    ValGuard me;
    const ValGuard *g;

    if (tp->binLink != NULL && tp->binLink->ref != NULL) {
	/* Un lien de frontière : l'adresse de la cible, pas la cible. */

	TclType *refTp = NULL;

	if (TclAnnotInfo(value, NULL, &refTp, NULL, NULL) == 1
		&& refTp == tp->binLink->ref) {
	    if (variantOut != NULL) {
		*variantOut = -1;
	    }
	    return TCL_OK;
	}
    }
    if (variantHint < 0 && tp->kind == TCLT_SUM) {
	/* Un élément déjà balisé ({tEXt}...) garde sa variante. */
	TclType *ownTp = NULL;
	int ownVariant = -1;

	if (TclAnnotInfo(value, NULL, &ownTp, &ownVariant, NULL) == 1
		&& ownTp != NULL && ownVariant >= 0
		&& TclTypeSumRoot(ownTp) == TclTypeSumRoot(tp)) {
	    variantHint = ownVariant;	/* v18b : S/v compte comme S */
	}
    }
    if (tp->kind == TCLT_SUM && value->typePtr != NULL) {
	/* v18b : la charge d'une somme peut être une valeur d'une autre somme
	 * (mesure/some/celsius) : son annotation lui appartient, elle est
	 * gardée pour la validation de la variante */
	TclType *ownTp = NULL;

	if (TclAnnotInfo(value, NULL, &ownTp, NULL, NULL) == 1
		&& ownTp != NULL && ownTp->kind == TCLT_SUM
		&& TclTypeSumRoot(ownTp) != TclTypeSumRoot(tp)) {
	    sumPayload = value;
	}
    }
    value = TCL_ANNOT_CONTENT(value);	/* une valeur annotée : son contenu */
    if (sumPayload != NULL) {
	value = sumPayload;
    }
    if (tp->pred != NULL && tp->predBase != NULL) {
	/* v17u : le type restreint, puis le prédicat */
	if (ValidateG(interp, tp->predBase, value, variantHint, variantOut,
		up) != TCL_OK) {
	    return TCL_ERROR;
	}
	return PredCheck(interp, tp, value);
    }
    me.tp = tp;
    me.value = value;
    me.up = up;
    if (tp->kind != TCLT_INT && tp->kind != TCLT_DOUBLE
	    && tp->kind != TCLT_STRING) {
	for (g = up; g != NULL; g = g->up) {
	    if (g->tp == tp && (g->value == value
		    || strcmp(Tcl_GetString(g->value),
			    Tcl_GetString(value)) == 0)) {
		if (variantOut != NULL) {
		    *variantOut = -1;
		}
		ERR(interp, "RECURSIVE", "value \"%s\" has no finite "
			"decomposition as %s", Tcl_GetString(value), tp->name);
		return TCL_ERROR;
	    }
	}
    }

    if (variantOut != NULL) {
	*variantOut = -1;
    }
    switch (tp->kind) {
    case TCLT_STRING:
	if (tp->binKind != TCLBIN_NONE) {
	    return BinStringValid(interp, tp, value);
	}
	return TCL_OK;
    case TCLT_INT:
	if (!IsIntegerValue(value)) {
	    ERR(interp, "INT", "expected integer but got \"%s\"",
		    Tcl_GetString(value));
	    return TCL_ERROR;
	}
	if (tp->bitWidth > 0) {
	    mp_int big;
	    int fits;

	    if (Tcl_GetBignumFromObj(NULL, value, &big) != TCL_OK) {
		return TCL_ERROR;
	    }
	    fits = !mp_isneg(&big)
		    && (Tcl_Size) mp_count_bits(&big) <= tp->bitWidth;
	    mp_clear(&big);
	    if (!fits) {
		ERR(interp, "BITS", "value \"%s\" does not fit in %s (%"
			TCL_SIZE_MODIFIER "d bits)", Tcl_GetString(value),
			tp->name, tp->bitWidth);
		return TCL_ERROR;
	    }
	}
	if (tp->binKind == TCLBIN_UINT || tp->binKind == TCLBIN_SINT) {
	    mp_int big;
	    int fits;

	    if (Tcl_GetBignumFromObj(NULL, value, &big) != TCL_OK) {
		return TCL_ERROR;
	    }
	    fits = BinIntFits(&big, (int) (tp->binSize * 8),
		    tp->binKind == TCLBIN_SINT);
	    mp_clear(&big);
	    if (!fits) {
		ERR(interp, "BIN", "value \"%s\" does not fit in %s",
			Tcl_GetString(value), tp->name);
		return TCL_ERROR;
	    }
	}
	return TCL_OK;
    case TCLT_DOUBLE:
	if (Tcl_GetDoubleFromObj(NULL, value, &dbl) != TCL_OK) {
	    ERR(interp, "DOUBLE", "expected floating-point number but got "
		    "\"%s\"", Tcl_GetString(value));
	    return TCL_ERROR;
	}
	return TCL_OK;
    case TCLT_LIST:
	if (TclCompactHolds(value, tp->elem, &n)) {
	    /* forme compacte : ses cases sont valides par construction */
	    return TclTypeListLenCheck(interp, tp, n);
	}
	if (Tcl_ListObjGetElements(interp, value, &n, &elems) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (TclTypeListLenCheck(interp, tp, n) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (tp->elem->kind != TCLT_STRING || tp->elem->nominal) {
	    for (i = 0; i < n; i++) {
		/* 24/11 : le même objet que le précédent (lrepeat) : déjà
		 * vérifié, la vérification ne dépend que de la valeur */
		if (i > 0 && elems[i] == elems[i - 1]) {
		    continue;
		}
		if (ValidateG(interp, tp->elem, elems[i], -1, NULL, &me)
			!= TCL_OK) {
		    return TCL_ERROR;
		}
	    }
	}
	return TCL_OK;
    case TCLT_DICT: {
	Tcl_DictSearch search;
	Tcl_Obj *k, *v;
	int done, rc = TCL_OK;

	if (Tcl_DictObjFirst(interp, value, &search, &k, &v, &done)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
	for (; !done; Tcl_DictObjNext(&search, &k, &v, &done)) {
	    if (!TclTypeDictKeyAllowed(tp, Tcl_GetString(k))) {
		ERR(interp, "DICT", "key \"%s\" is not allowed in %s",
			Tcl_GetString(k), tp->name);
		rc = TCL_ERROR;
		break;
	    }
	    if (ValidateG(interp, tp->elem, v, -1, NULL, &me) != TCL_OK) {
		rc = TCL_ERROR;
		break;
	    }
	}
	Tcl_DictObjDone(&search);
	if (rc == TCL_OK && tp->keyed) {
	    for (i = 0; i < tp->nkeys; i++) {
		Tcl_Obj *got = NULL;

		if (tp->keys[i].optional) {
		    continue;
		}
		if (Tcl_DictObjGet(NULL, value, tp->keys[i].name, &got)
			!= TCL_OK || got == NULL) {
		    ERR(interp, "DICT", "key \"%s\" is missing in %s",
			    Tcl_GetString(tp->keys[i].name), tp->name);
		    return TCL_ERROR;
		}
	    }
	}
	return rc;
    }
    case TCLT_VAR:
	/* Syntaxe seulement : la variable peut ne pas exister encore. */
	if (Tcl_GetString(value)[0] == '\0') {
	    ERR(interp, "VAR", "expected a variable name but got an empty "
		    "string");
	    return TCL_ERROR;
	}
	return TCL_OK;
    case TCLT_PRODUCT:
	if (Tcl_ListObjGetElements(interp, value, &n, &elems) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (n != tp->nfields) {
	    ERR(interp, "PRODUCT", "%s needs %" TCL_SIZE_MODIFIER "d values "
		    "but got %" TCL_SIZE_MODIFIER "d", tp->name,
		    tp->nfields, n);
	    return TCL_ERROR;
	}
	for (i = 0; i < n; i++) {
	    /* S($champ) : la variante est celle que nomme le champ frère. */
	    if (ValidateG(interp, tp->fields[i].type, elems[i],
		    TclTypeTagVariantFrom(tp, i, elems, n), NULL, &me)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	}
	return TCL_OK;
    case TCLT_SUM: {
	int first = -1, prefer = -1;

	if (tp->variantOf != NULL) {
	    /* v18b : S/v, la seule variante permise */
	    if (variantHint >= 0 && variantHint != (int) tp->variantIdx) {
		ERR(interp, "VARIANT", "value \"%s\" is %s/%s, not %s",
			Tcl_GetString(value), tp->variantOf->name,
			variantHint < tp->nfields
			? MemberName(tp, variantHint) : "?", tp->name);
		return TCL_ERROR;
	    }
	    variantHint = (int) tp->variantIdx;
	}

	if (TclSumTagged(tp)) {
	    /* v16w : la valeur écrit sa variante ; rien n'est deviné */
	    Tcl_Obj *pl = NULL;
	    int vi = TclSumDecode(tp, value, &pl);

	    if (vi < 0) {
		SumFormError(interp, tp, value);
		return TCL_ERROR;
	    }
	    if (variantHint >= 0 && vi != variantHint) {
		ERR(interp, "SUM", "value \"%s\" is variant %s of %s, not %s",
			Tcl_GetString(value), tp->fields[vi].name != NULL
			? Tcl_GetString(tp->fields[vi].name)
			: Tcl_GetString(tp->fields[vi].literal), tp->name,
			variantHint < tp->nfields
			&& tp->fields[variantHint].name != NULL
			? Tcl_GetString(tp->fields[variantHint].name) : "?");
		return TCL_ERROR;
	    }
	    if (pl != NULL) {
		Tcl_IncrRefCount(pl);
		if (ValidateG(interp, tp->fields[vi].type, pl, -1, NULL, &me)
			!= TCL_OK) {
		    Tcl_DecrRefCount(pl);
		    if (interp != NULL) {
			Tcl_Obj *m = Tcl_GetObjResult(interp);

			Tcl_IncrRefCount(m);
			Tcl_SetObjResult(interp, Tcl_ObjPrintf("variant %s of "
				"%s: %s", Tcl_GetString(tp->fields[vi].name),
				tp->name, Tcl_GetString(m)));
			Tcl_DecrRefCount(m);
		    }
		    return TCL_ERROR;
		}
		Tcl_DecrRefCount(pl);
	    }
	    if (variantOut != NULL) {
		*variantOut = vi;
	    }
	    return TCL_OK;
	}
	if (variantHint <= -2) {
	    /* -2 - v : la variante courante, qui départage des variantes
	     * également strictes (écriture dans une variable typée) ; v17z :
	     * plus pour une somme, où la variante n'est jamais collante (une
	     * égalité est une erreur, l'étiquette la lève) */
	    prefer = TclSumStrict(tp) ? -1 : -2 - variantHint;
	    variantHint = -1;
	}

	if (variantHint < 0 && tp->binTag != NULL && tp->binTag[0] == '=') {
	    /* S(nom) : la variante est CHOISIE, il n'y a rien à deviner */

	    for (i = 0; i < tp->nfields; i++) {
		if (strcmp(Tcl_GetString(tp->fields[i].name),
			tp->binTag + 1) == 0) {
		    variantHint = (int) i;
		    break;
		}
	    }
	}
	if (variantHint >= 0) {
	    if (variantHint >= tp->nfields
		    || !VariantAccepts(&tp->fields[variantHint], value, &me)) {
		if (variantHint < tp->nfields && tp->binTag == NULL
			&& tp->fields[variantHint].type != NULL
			&& TclTypeValidate(interp, tp->fields[variantHint].type,
			value, -1, NULL) != TCL_OK) {
		    return TCL_ERROR;	/* v17z : le message du type */
		}
		if (tp->variantOf != NULL) {
		    ERR(interp, "SUM", "value \"%s\" is not a %s",
			    Tcl_GetString(value), tp->name);
		} else {
		    ERR(interp, "SUM", "value \"%s\" is not valid for that "
			    "variant of %s", Tcl_GetString(value), tp->name);
		}
		return TCL_ERROR;
	    }
	    if (variantOut != NULL) {
		*variantOut = variantHint;
	    }
	    return TCL_OK;
	}
	if (tp->sumMode == TCLT_SUM_UNION && tp->nfields == 2
		&& tp->fields[0].type != NULL && tp->fields[1].type != NULL
		&& CanonDisjoint(tp->fields[0].type, tp->fields[1].type)) {
	    /*
	     * v17b : une union entier | double (le nombre de Tcl) : une seule
	     * lecture du nombre dit l'alternative (entier, grand entier :
	     * l'entier ; double : le double), au lieu d'essayer les deux.
	     * C'est le choix de la plus stricte, sans la recherche.
	     */
	    int ii = tp->fields[0].type->kind == TCLT_INT ? 0 : 1;
	    void *cd;
	    int nt, pick = -1;

	    if (Tcl_GetNumberFromObj(NULL, value, &cd, &nt) == TCL_OK) {
		pick = (nt == TCL_NUMBER_DOUBLE) ? 1 - ii
			: (nt == TCL_NUMBER_INT || nt == TCL_NUMBER_BIG) ? ii : -1;
	    }
	    if (pick >= 0) {
		const TclType *pt = tp->fields[pick].type;

		/* un int ou un double ordinaires : la lecture du nombre suffit ;
		 * un raffinement (int(u,8), double(32)...) se vérifie */
		if (!(pt->refine == 0 && pt->binKind == TCLBIN_NONE
			&& pt->bitWidth == 0 && pt->under == NULL)
			&& !VariantAccepts(&tp->fields[pick], value, &me)) {
		    pick = -1;
		}
	    }
	    if (pick >= 0) {
		if (variantOut != NULL) {
		    *variantOut = pick;
		}
		return TCL_OK;
	    }
	}
	{
	    /*
	     * Déduction par la plus stricte : parmi les variantes qui
	     * acceptent la valeur, on garde celles qu'aucune autre ne bat
	     * (strictement plus spécifique). Une seule : c'est elle. Plusieurs
	     * (même forme, ou formes incomparables) : erreur qui propose
	     * l'étiquette.
	     */
	    int ok[64], *acc = ok;
	    Tcl_Size nacc = 0, a, b, nmin = 0;

	    if (tp->nfields > 64) {
		acc = (int *) Tcl_Alloc(tp->nfields * sizeof(int));
	    }
	    for (i = 0; i < tp->nfields; i++) {
		if (VariantAccepts(&tp->fields[i], value, &me)) {
		    acc[nacc++] = (int) i;
		}
	    }
	    if (TclSumStrict(tp)) {
		/*
		 * v17z : une somme ne départage pas par la plus stricte (la
		 * leçon de la v16n : une somme dont une variante accepte tout,
		 * texte, liste, accepterait n'importe quoi en silence). Un
		 * littéral, une seule valeur, l'emporte ; sinon une seule
		 * variante doit accepter la valeur, l'étiquette choisit.
		 */
		for (a = 0; a < nacc; a++) {
		    if (tp->fields[acc[a]].type == NULL) {
			acc[0] = acc[a];
			nacc = 1;
			break;
		    }
		}
		nmin = nacc;
		goto chosen;
	    }
	    for (a = 0; a < nacc; a++) {
		int beaten = 0;

		for (b = 0; b < nacc && !beaten; b++) {
		    beaten = (b != a
			    && VariantIncludes(&tp->fields[acc[b]],
				    &tp->fields[acc[a]])
			    && !VariantIncludes(&tp->fields[acc[a]],
				    &tp->fields[acc[b]]));
		}
		if (!beaten) {
		    acc[nmin++] = acc[a];	/* a >= nmin : sans risque */
		}
	    }
	    for (a = 0; nmin > 1 && a < nmin; a++) {
		if (acc[a] == prefer) {
		    acc[0] = prefer;
		    nmin = 1;
		}
	    }
	  chosen:
	    if (nmin == 1) {
		first = acc[0];
	    } else if (nmin > 1) {
		if (interp != NULL) {
		    /* une copie du texte : value peut n'avoir aucune référence,
		     * et la liste q la libérerait en partant */
		    Tcl_Obj *vs = Tcl_NewStringObj(Tcl_GetString(value), -1);
		    Tcl_Obj *msg = Tcl_NewObj(), *q = Tcl_NewListObj(1, &vs);
		    Tcl_Obj *n0 = tp->fields[acc[0]].name;

		    Tcl_IncrRefCount(q);
		    Tcl_AppendPrintfToObj(msg, "value \"%s\" fits variants ",
			    Tcl_GetString(value));
		    for (a = 0; a < nmin; a++) {
			Tcl_Obj *nm = tp->fields[acc[a]].name;

			Tcl_AppendToObj(msg, a == 0 ? "" :
				(a == nmin - 1 ? " and " : ", "), -1);
			if (nm != NULL) {
			    Tcl_AppendObjToObj(msg, nm);
			} else {
			    /* variante anonyme : son rang et sa forme */
			    Tcl_AppendPrintfToObj(msg, "#%d (%s)", acc[a] + 1,
				    tp->fields[acc[a]].type != NULL
				    ? tp->fields[acc[a]].type->name
				    : Tcl_GetString(tp->fields[acc[a]].literal));
			}
		    }
		    if (n0 != NULL) {
			const char *v0 = Tcl_GetString(n0);

			Tcl_AppendPrintfToObj(msg, " of %s%s: write {/%s}%s",
				tp->name, TclSumStrict(tp) ? "" : " equally", v0,
				Tcl_GetString(q));
		    } else {
			Tcl_AppendPrintfToObj(msg, " of %s equally: name the "
				"variants to choose one", tp->name);
		    }
		    Tcl_DecrRefCount(q);
		    Tcl_SetObjResult(interp, msg);
		    Tcl_SetErrorCode(interp, "TCL", "TYPE", "AMBIGUOUS",
			    tp->name, n0 != NULL ? Tcl_GetString(n0) : "",
			    (char *) NULL);
		}
		if (acc != ok) {
		    Tcl_Free(acc);
		}
		return TCL_ERROR;
	    }
	    if (acc != ok) {
		Tcl_Free(acc);
	    }
	}
	if (first < 0) {
	    ERR(interp, "SUM", "value \"%s\" matches no variant of %s",
		    Tcl_GetString(value), tp->name);
	    return TCL_ERROR;
	}
	if (variantOut != NULL) {
	    *variantOut = first;
	}
	return TCL_OK;
    }
    }
    return TCL_ERROR;
}

/*
 * Champ idx d'un produit dont le type est une somme S($champ) : la variante
 * est celle dont le NOM est la valeur du champ frère `champ` (un champ déjà
 * lu ou déjà donné). vals : les valeurs des champs (NULL : pas encore
 * connue). Rend l'indice de la variante, ou -1 (pas de sélecteur, champ
 * frère inconnu, ou valeur qui ne nomme aucune variante : la validation
 * dira alors ce qui ne va pas).
 */
int
TclTypeTagVariantFrom(const TclType *prod, Tcl_Size idx, Tcl_Obj *const *vals,
	Tcl_Size nvals)
{
    const TclType *ft;
    Tcl_Size j, v;
    const char *tv;
    Tcl_WideInt wt, wv;
    int tIsInt;

    if (prod == NULL || prod->kind != TCLT_PRODUCT || idx < 0
	    || idx >= prod->nfields) {
	return -1;
    }
    ft = prod->fields[idx].type;
    if (ft == NULL || ft->kind != TCLT_SUM || ft->binTag == NULL
	    || ft->binTag[0] == '=') {
	return -1;
    }
    j = TclTypeFieldIndex(prod, ft->binTag);
    if (j < 0 || j >= nvals || vals[j] == NULL) {
	return -1;
    }
    tv = Tcl_GetString(TCL_ANNOT_CONTENT(vals[j]));
    tIsInt = (Tcl_GetWideIntFromObj(NULL, TCL_ANNOT_CONTENT(vals[j]), &wt)
	    == TCL_OK);
    for (v = 0; v < ft->nfields; v++) {
	Tcl_Obj *name = ft->fields[v].name;

	if (name == NULL) {
	    continue;
	}
	if (strcmp(Tcl_GetString(name), tv) == 0) {
	    return (int) v;
	}
	if (tIsInt && Tcl_GetWideIntFromObj(NULL, name, &wv) == TCL_OK
		&& wv == wt) {
	    return (int) v;		/* 0x04 et 4 nomment la même variante */
	}
    }
    return -1;
}

int
TclTypeTagVariant(const TclType *prod, Tcl_Size idx, Tcl_Obj *content)
{
    Tcl_Obj **elems;
    Tcl_Size n;

    if (prod == NULL || prod->kind != TCLT_PRODUCT || content == NULL
	    || Tcl_ListObjGetElements(NULL, content, &n, &elems) != TCL_OK) {
	return -1;
    }
    return TclTypeTagVariantFrom(prod, idx, elems, n);
}

/* Termination : un type récursif doit avoir une valeur finie (§4). */
/* --------------------------------------------------------------------
 * Valeurs par défaut des clés manquantes : dict(x?=0, y?=0).int
 *
 * Elles sont validées à la DÉFINITION du type (tclTypeParse.c), donc ici
 * il n'y a rien à revalider. Le remplissage traverse les collections, les
 * produits et la variante courante d'une somme, mais seulement quand le type
 * contient un défaut quelque part (NeedsFill).
 * -------------------------------------------------------------------- */

static int
NeedsFillS(const TclType *tp, const TclType **stack, int depth)
{
    Tcl_Size i;
    int k;

    if (depth >= 64) {
	return 0;
    }
    for (k = 0; k < depth; k++) {
	if (stack[k] == tp) {
	    return 0;			/* type récursif : déjà en cours d'examen */
	}
    }
    stack[depth] = tp;
    switch (tp->kind) {
    case TCLT_VAR:
	return 1;			/* les noms sont à canoniser */
    case TCLT_DICT:
	if (tp->keyed) {
	    return 1;		/* au moins pour remettre les clés dans l'ordre */
	}
	return NeedsFillS(tp->elem, stack, depth + 1);
    case TCLT_LIST:
	return NeedsFillS(tp->elem, stack, depth + 1);
    case TCLT_PRODUCT:
	for (i = 0; i < tp->nfields; i++) {
	    if (NeedsFillS(tp->fields[i].type, stack, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    case TCLT_SUM:
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type != NULL
		    && NeedsFillS(tp->fields[i].type, stack, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    default:
	return 0;
    }
}

static int
NeedsFill(const TclType *tp, int depth)
{
    const TclType *stack[64];

    (void) depth;
    return NeedsFillS(tp, stack, 0);
}

/*
 * Lie la valeur d'un champ var à sa variable : nom canonique, contrôles de
 * type. obj est modifié en place.
 */

static int
BindVar(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *obj)
{
    Tcl_Obj *canon;
    TclType *vt;
    const char *c;

    if (TclVarRefCanon(interp, obj, &canon) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(canon);
    c = Tcl_GetString(canon);
    vt = TclVarRefType(interp, c);
    if (tp->varTyped && vt == NULL) {
	ERR(interp, "VAR", "variable \"%s\" must be a typed variable "
		"(declared with set {type}name ...)", c);
	Tcl_DecrRefCount(canon);
	return TCL_ERROR;
    }
    if (vt != NULL && !TclTypeIncludes(vt, tp->elem)) {
	ERR(interp, "VAR", "variable \"%s\" has type %s, which is not "
		"included in %s", c, vt->name, tp->elem->name);
	Tcl_DecrRefCount(canon);
	return TCL_ERROR;
    }
    Tcl_SetStringObj(obj, c, TCL_AUTO_LENGTH);
    Tcl_DecrRefCount(canon);
    return TCL_OK;
}

/* obj est un objet PRIVÉ, déjà valide pour tp ; il est modifié en place.
 * variant (>= 0) désigne la variante courante quand tp est une somme. */
static int
FillDefaults(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *obj,
	int variant, int depth)
{
    Tcl_Size i, n;
    Tcl_Obj *copy, *e;

    if (depth > 2000 || !NeedsFill(tp, 0)) {
	return TCL_OK;
    }
    if (tp->kind == TCLT_SUM && TclIsAnnotated(obj)
	    && TclAnnotIsSettled(obj)) {
	/* v17z : un élément d'une somme déjà typé (il garde sa variante) a
	 * été complété en entrant ; le refaire ici le réécrirait en texte
	 * (BindVar), et sa variante serait perdue */
	TclType *ot = NULL;

	if (TclAnnotInfo(obj, NULL, &ot, NULL, NULL) == 1 && ot == tp) {
	    return TCL_OK;
	}
    }
    switch (tp->kind) {
    case TCLT_VAR:
	return BindVar(interp, tp, obj);
    case TCLT_DICT: {
	TclObjVec keys = {NULL, 0, 0}, vals = {NULL, 0, 0};
	int rc = TCL_ERROR;

	/* 1. les valeurs présentes, si leur type contient des défauts */
	if (NeedsFill(tp->elem, 0)) {
	    Tcl_DictSearch search;
	    Tcl_Obj *k, *v;
	    int done;

	    if (Tcl_DictObjFirst(interp, obj, &search, &k, &v, &done)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    for (; !done; Tcl_DictObjNext(&search, &k, &v, &done)) {
		copy = Tcl_DuplicateObj(v);
		if (FillDefaults(interp, tp->elem, copy, -1, depth + 1)
			!= TCL_OK) {
		    TclDiscard(copy);
		    Tcl_DictObjDone(&search);
		    goto dictDone;
		}
		TclVecAdd(&keys, k);
		TclVecAdd(&vals, copy);
	    }
	    Tcl_DictObjDone(&search);
	    for (i = 0; i < keys.n; i++) {
		if (Tcl_DictObjPut(interp, obj, keys.v[i], vals.v[i])
			!= TCL_OK) {
		    goto dictDone;
		}
	    }
	}
	/* 2. les clés manquantes qui ont un défaut, dans l'ordre écrit */
	for (i = 0; i < tp->nkeys; i++) {
	    Tcl_Obj *got = NULL;

	    if (tp->keys[i].defval == NULL && tp->keys[i].defcmd == NULL) {
		continue;
	    }
	    if (Tcl_DictObjGet(NULL, obj, tp->keys[i].name, &got) != TCL_OK) {
		goto dictDone;
	    }
	    if (got == NULL && tp->keys[i].defcmd != NULL) {
		/* défaut calculé : le script tourne à chaque construction */
		char what[200];

		snprintf(what, sizeof(what), "key \"%s\" of %s",
			Tcl_GetString(tp->keys[i].name), tp->name);
		if (TclTypeRunDefault(interp, what, tp->keys[i].defcmd, &copy)
			!= TCL_OK) {
		    goto dictDone;
		}
		Tcl_IncrRefCount(copy);
		if (TclTypeValidate(interp, tp->elem, copy, -1, NULL) != TCL_OK
			|| FillDefaults(interp, tp->elem, copy, -1, depth + 1)
			!= TCL_OK
			|| Tcl_DictObjPut(interp, obj, tp->keys[i].name, copy)
			!= TCL_OK) {
		    Tcl_DecrRefCount(copy);
		    goto dictDone;
		}
		Tcl_DecrRefCount(copy);
	    } else if (got == NULL) {
		copy = Tcl_DuplicateObj(tp->keys[i].defval);
		if (FillDefaults(interp, tp->elem, copy, -1, depth + 1)
			!= TCL_OK
			|| Tcl_DictObjPut(interp, obj, tp->keys[i].name, copy)
			!= TCL_OK) {
		    TclDiscard(copy);
		    goto dictDone;
		}
	    }
	}
	/* 3. ordre canonique : celui de la DÉFINITION du type. Toutes les
	 * clés présentes sont admises (validé), donc aucune n'est perdue. */
	if (tp->keyed) {
	    TclObjVec ordered = {NULL, 0, 0};
	    Tcl_Size cur;
	    int ok = 0;

	    for (i = 0; i < tp->nkeys; i++) {
		Tcl_Obj *got = NULL;

		if (Tcl_DictObjGet(NULL, obj, tp->keys[i].name, &got) != TCL_OK) {
		    TclVecFree(&ordered);
		    goto dictDone;
		}
		if (got != NULL) {
		    TclVecAdd(&ordered, tp->keys[i].name);
		    TclVecAdd(&ordered, got);
		}
	    }
	    ok = (Tcl_ListObjLength(interp, obj, &cur) == TCL_OK)
		    && (Tcl_ListObjReplace(interp, obj, 0, cur, ordered.n,
			    ordered.v) == TCL_OK);
	    TclVecFree(&ordered);
	    if (!ok) {
		goto dictDone;
	    }
	}
	rc = TCL_OK;
      dictDone:
	TclVecFree(&keys);
	TclVecFree(&vals);
	return rc;
    }
    case TCLT_LIST:
	if (Tcl_ListObjLength(interp, obj, &n) != TCL_OK) {
	    return TCL_ERROR;
	}
	for (i = 0; i < n; i++) {
	    if (Tcl_ListObjIndex(interp, obj, i, &e) != TCL_OK) {
		return TCL_ERROR;
	    }
	    copy = Tcl_DuplicateObj(e);
	    if (FillDefaults(interp, tp->elem, copy, -1, depth + 1) != TCL_OK
		    || Tcl_ListObjReplace(interp, obj, i, 1, 1, &copy)
		    != TCL_OK) {
		TclDiscard(copy);
		return TCL_ERROR;
	    }
	}
	return TCL_OK;
    case TCLT_PRODUCT:
	for (i = 0; i < tp->nfields; i++) {
	    if (!NeedsFill(tp->fields[i].type, 0)) {
		continue;
	    }
	    if (Tcl_ListObjIndex(interp, obj, i, &e) != TCL_OK) {
		return TCL_ERROR;
	    }
	    copy = Tcl_DuplicateObj(e);
	    if (FillDefaults(interp, tp->fields[i].type, copy, -1, depth + 1)
		    != TCL_OK
		    || Tcl_ListObjReplace(interp, obj, i, 1, 1, &copy)
		    != TCL_OK) {
		TclDiscard(copy);
		return TCL_ERROR;
	    }
	}
	return TCL_OK;
    case TCLT_SUM:
	if (variant < 0) {
	    TclTypeValidate(NULL, tp, obj, -1, &variant);
	}
	if (variant >= 0 && variant < tp->nfields
		&& tp->fields[variant].type != NULL && TclSumTagged(tp)) {
	    /* v16w : la charge, deuxième élément de "v charge" (une valeur
	     * déjà typée est complète) */
	    Tcl_Obj *pl = NULL, *plc;

	    if (TclIsAnnotated(obj)
		    || Tcl_ListObjIndex(NULL, obj, 1, &pl) != TCL_OK
		    || pl == NULL) {
		return TCL_OK;
	    }
	    plc = Tcl_DuplicateObj(pl);
	    Tcl_IncrRefCount(plc);
	    if (FillDefaults(interp, tp->fields[variant].type, plc, -1,
		    depth + 1) != TCL_OK) {
		Tcl_DecrRefCount(plc);
		return TCL_ERROR;
	    }
	    if (strcmp(Tcl_GetString(plc), Tcl_GetString(pl)) != 0) {
		Tcl_ListObjReplace(NULL, obj, 1, 1, 1, &plc);
	    }
	    Tcl_DecrRefCount(plc);
	    return TCL_OK;
	}
	if (variant >= 0 && variant < tp->nfields
		&& tp->fields[variant].type != NULL) {
	    return FillDefaults(interp, tp->fields[variant].type, obj, -1,
		    depth + 1);
	}
	return TCL_OK;
    default:
	return TCL_OK;
    }
}

int
TclTypeComplete(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *content,
	int variantHint, int *variantOut)
{
    int variant = -1;

    if (variantHint >= 0 && variantHint < tp->nfields
	    && tp->kind == TCLT_SUM && !TclSumTagged(tp)) {
	/*
	 * v17z : une variante désignée (étiquette {/v}, type S.v) : la valeur
	 * est sa charge, complétée et normalisée dans le type de la variante ;
	 * la variante reste en métadonnée (variantOut).
	 */
	const TclTypeField *f = &tp->fields[variantHint];

	if (f->type == NULL) {
	    if (strcmp(Tcl_GetString(content), Tcl_GetString(f->literal))
		    != 0 && Tcl_GetCharLength(content) > 0) {
		ERR(interp, "SUM", "variant %s of %s takes no value, got \"%s\"",
			Tcl_GetString(f->literal), tp->name,
			Tcl_GetString(content));
		return TCL_ERROR;
	    }
	    Tcl_SetStringObj(content, Tcl_GetString(f->literal), -1);
	} else {
	    /* (v18b : une valeur de cette somme, annotée : sa charge) */
	    TclType *ct = NULL;
	    Tcl_Obj *pl = content;

	    if (TclAnnotInfo(content, &pl, &ct, NULL, NULL) != 1
		    || ct == NULL || TclTypeSumRoot(ct) != TclTypeSumRoot(tp)) {
		pl = content;
	    }
	    if (TclTypeComplete(interp, f->type, pl, -1, NULL) != TCL_OK) {
		return TCL_ERROR;
	    }
	}
	if (variantOut != NULL) {
	    *variantOut = variantHint;
	}
	return TCL_OK;
    }
    if (variantHint >= 0 && variantHint < tp->nfields && TclSumTagged(tp)) {
	/*
	 * v16w : une variante désignée (étiquette {/v}, type S.v) avec sa
	 * charge : la charge est complétée dans son type, puis content (privé)
	 * devient la valeur de la somme, "v charge".
	 */
	const TclTypeField *f = &tp->fields[variantHint];

	if (f->type == NULL) {
	    if (strcmp(Tcl_GetString(content), Tcl_GetString(f->literal))
		    != 0 && Tcl_GetCharLength(content) > 0) {
		ERR(interp, "SUM", "variant %s of %s takes no value, got \"%s\"",
			Tcl_GetString(f->literal), tp->name,
			Tcl_GetString(content));
		return TCL_ERROR;
	    }
	    Tcl_SetStringObj(content, Tcl_GetString(f->literal), -1);
	} else {
	    Tcl_Obj *pl = Tcl_DuplicateObj(content), *pair[2];

	    Tcl_IncrRefCount(pl);
	    if (TclTypeComplete(interp, f->type, pl, -1, NULL) != TCL_OK) {
		Tcl_DecrRefCount(pl);
		return TCL_ERROR;
	    }
	    pair[0] = f->name;
	    pair[1] = pl;
	    Tcl_SetListObj(content, 2, pair);
	    Tcl_DecrRefCount(pl);
	}
	if (variantOut != NULL) {
	    *variantOut = variantHint;
	}
	return TCL_OK;
    }
    if (variantHint <= -2 && TclSumTagged(tp)) {
	variantHint = -1;		/* la valeur dit sa variante */
    }
    if (TclTypeValidate(interp, tp, content, variantHint, &variant)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (variantOut != NULL) {
	*variantOut = variant;
    }
    if (tp->kind == TCLT_SUM && !TclSumTagged(tp) && variant >= 0
	    && variant < tp->nfields && tp->fields[variant].type != NULL) {
	/* v17z : variante déduite : la charge normalisée dans son type
	 * (v18b : une valeur de cette somme, annotée : sa charge) */
	TclType *ct = NULL;
	Tcl_Obj *pl = content;

	if (TclAnnotInfo(content, &pl, &ct, NULL, NULL) != 1 || ct == NULL
		|| TclTypeSumRoot(ct) != TclTypeSumRoot(tp)) {
	    pl = content;
	}
	return TclTypeComplete(interp, tp->fields[variant].type, pl, -1,
		NULL);
    }
    return FillDefaults(interp, tp, content, variant, 0);
}

static int
Inhabited(const TclType *tp, const TclType **stack, int depth)
{
    Tcl_Size i;

    if (depth >= 64) {
	return 1;
    }
    for (i = 0; i < depth; i++) {
	if (stack[i] == tp) {
	    return 0;
	}
    }
    switch (tp->kind) {
    case TCLT_PRODUCT:
	stack[depth] = tp;
	for (i = 0; i < tp->nfields; i++) {
	    if (!Inhabited(tp->fields[i].type, stack, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    case TCLT_SUM:
	stack[depth] = tp;
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type == NULL
		    || Inhabited(tp->fields[i].type, stack, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    default:
	return 1;		/* scalaires, collections (vides possibles) */
    }
}

/* --------------------------------------------------------------------
 * Résolution des noms, interning et tri des variantes (§4)
 *
 * L'analyse du texte d'un type est dans tclTypeParse.c : ce fichier ne
 * garde que ce qui touche à la table.
 * -------------------------------------------------------------------- */

/* Analyse TEXT avec les noms résolus dans l'espace de OWNER (un nom
 * qualifié : ::geom::matrix) : le corps d'une famille. */
int
TclTypesCompileIn(Tcl_Interp *interp, TypeData *d, const char *owner,
	const char *text, Tcl_Size len, TypeEnv *envPtr)
{
    Namespace *save = d->ctxNs, *ns = NULL;
    const char *last = NULL, *p;
    int rc;

    for (p = owner; p[0] != '\0' && p[0] != '('; p++) {
	if (p[0] == ':' && p[1] == ':') {
	    last = p;
	}
    }
    if (last != NULL && last > owner && interp != NULL) {
	Tcl_DString nd;

	Tcl_DStringInit(&nd);
	Tcl_DStringAppend(&nd, owner, last - owner);
	ns = (Namespace *) Tcl_FindNamespace(interp, Tcl_DStringValue(&nd),
		NULL, TCL_GLOBAL_ONLY);
	Tcl_DStringFree(&nd);
    } else if (interp != NULL) {
	ns = ((Interp *) interp)->globalNsPtr;
    }
    d->ctxNs = ns;
    rc = TclCompileType(interp, text, len, envPtr);
    d->ctxNs = save;
    return rc;
}

TclType *
TclTypesResolve(Tcl_Interp *interp, TypeData *d, const char *selfName,
	TclType *self, const char *w, Tcl_Size len)
{
    char *name = DupStr(w, len);
    Tcl_HashEntry *hPtr;
    TclType *tp = NULL;
    int isSelf = 0;

    hPtr = TclTypesFindName(interp, d, &d->names, name, len, selfName,
	    &isSelf);
    if (isSelf) {
	Tcl_Free(name);
	return self;
    }
    if (hPtr == NULL) {
	ERR(interp, "UNKNOWN", "unknown type \"%s\"", name);
    } else {
	tp = (TclType *) Tcl_GetHashValue(hPtr);
	if (tp == NULL) {
	    ERR(interp, "RESERVED", "type \"%s\" is reserved and has no "
		    "meaning in this version", name);
	}
    }
    Tcl_Free(name);
    return tp;
}

static int
DuplicateName(const TclTypeField *fields, Tcl_Size n)
{
    Tcl_Size i, j;

    for (i = 0; i < n; i++) {
	for (j = i + 1; j < n; j++) {
	    if (fields[i].name != NULL && fields[j].name != NULL
		    && strcmp(Tcl_GetString(fields[i].name),
			    Tcl_GetString(fields[j].name)) == 0) {
		return 1;
	    }
	}
    }
    return 0;
}

/*
 * Ordre canonique des variantes : une variante plus spécifique passe avant
 * toute variante plus générale (§4), QUEL QUE SOIT l'ordre d'écriture.
 *
 * L'inclusion est un ordre PARTIEL : un tri par échanges adjacents ne
 * convient pas (une variante incomparable entre deux variantes comparables
 * bloquerait l'échange). On fait un tri topologique stable : on place à
 * chaque tour la première variante restante dont aucune autre variante
 * restante n'est strictement plus spécifique.
 */

static void
SortVariants(TclTypeField *f, Tcl_Size n)
{
    TclTypeField *out = (TclTypeField *) Tcl_Alloc(n * sizeof(*out));
    int *used = (int *) Tcl_Alloc(n * sizeof(int));
    Tcl_Size k, i, j;

    memset(used, 0, n * sizeof(int));
    for (k = 0; k < n; k++) {
	for (i = 0; i < n; i++) {
	    int blocked = 0;

	    if (used[i]) {
		continue;
	    }
	    for (j = 0; j < n && !blocked; j++) {
		blocked = (j != i && !used[j]
			&& VariantIncludes(&f[j], &f[i])
			&& !VariantIncludes(&f[i], &f[j]));
	    }
	    if (!blocked) {
		break;
	    }
	}
	if (i == n) {		/* garde-fou : cycle, normalement impossible */
	    for (i = 0; used[i]; i++) {
		/* premier restant */
	    }
	}
	out[k] = f[i];
	used[i] = 1;
    }
    memcpy(f, out, n * sizeof(*out));
    Tcl_Free(out);
    Tcl_Free(used);
}

/*
 * Fige un produit ou une somme. Prend possession de fields, y compris en
 * cas d'échec. Si into n'est pas NULL (racine d'un "type def"), le type
 * nominal est rempli ; sinon le type anonyme est interné par son nom
 * canonique (qui inclut les valeurs par défaut).
 */

TclType *
TclTypesFinish(Tcl_Interp *interp, TypeData *d, const char *selfName,
	TclTypeKind kind, TclTypeField *fields, Tcl_Size n, TclType *into)
{
    return TclTypesFinishSum(interp, d, selfName, kind, fields, n, into, 0);
}

/*
 * v16w : une union ("|") doit être disjointe : sa valeur est la charge
 * seule, et l'alternative se calcule à partir d'elle. NULL si elle l'est,
 * sinon un message (refcount 0).
 */
static Tcl_Obj *SumOverlapsEx(const TclType *tp, int canonical);

static Tcl_Obj *
UnionOverlap(const TclType *tp)
{
    Tcl_Obj *ov = SumOverlapsEx(tp, 1), *p0, *va, *vb, *msg = NULL;
    Tcl_Size nov = 0;

    Tcl_IncrRefCount(ov);
    Tcl_ListObjLength(NULL, ov, &nov);
    if (nov > 0) {
	Tcl_ListObjIndex(NULL, ov, 0, &p0);
	Tcl_ListObjIndex(NULL, p0, 0, &va);
	Tcl_ListObjIndex(NULL, p0, 1, &vb);
	msg = Tcl_ObjPrintf("union: alternatives %s and %s can take the same "
		"value, so the value could not tell which one it is; a union "
		"must be disjoint. Write a sum with \",\" to tag the "
		"alternatives", Tcl_GetString(va), Tcl_GetString(vb));
    }
    Tcl_DecrRefCount(ov);
    return msg;
}

TclType *
TclTypesFinishSum(Tcl_Interp *interp, TypeData *d, const char *selfName,
	TclTypeKind kind, TclTypeField *fields, Tcl_Size n, TclType *into,
	int isUnion)
{
    Tcl_DString ds;
    Tcl_HashEntry *hPtr;
    Tcl_Size i;
    int isNew;
    TclType *tp;

    (void) selfName;			/* v18a : plus de conflit nom/type */
    if (DuplicateName(fields, n)) {
	ERR(interp, "SYNTAX", "duplicate %s name in %s",
		kind == TCLT_SUM ? "variant" : "field",
		kind == TCLT_SUM ? "sum" : "product");
	goto fail;
    }
    if (kind == TCLT_SUM) {
	/* v18a : un nom de variante peut aussi être un nom de type : la
	 * variante s'écrit {/v} ou S/v, jamais {v} ni S.v. */
	if (!isUnion) {
	    /* v16w : la valeur d'une somme écrit le nom de sa variante :
	     * une variante typée a un nom */
	    for (i = 0; i < n; i++) {
		if (fields[i].type != NULL && fields[i].name == NULL) {
		    const char *tn = fields[i].type->name;
		    int anon = (strchr(tn, '<') != NULL);

		    ERR(interp, "SYNTAX", "variant %d of the sum has no name: "
			    "a label or a path chooses a variant by its name; "
			    "name it (%s%s%sname), or write a union with \"|\" "
			    "if the value itself tells the alternatives apart",
			    (int) i + 1, anon ? "{...}" : "{", anon ? "" : tn,
			    anon ? "" : "}");
		    goto fail;
		}
	    }
	}
	SortVariants(fields, n);
    } else {
	isUnion = 0;
    }

    if (into != NULL) {
	into->kind = kind;
	into->fields = fields;
	into->nfields = n;
	if (kind == TCLT_SUM) {
	    Tcl_Obj *msg;

	    into->sumMode = isUnion ? TCLT_SUM_UNION : TCLT_SUM_TAGGED;
	    if (isUnion && (msg = UnionOverlap(into)) != NULL) {
		if (interp != NULL) {
		    Tcl_SetObjResult(interp, msg);
		    Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNION",
			    (char *) NULL);
		} else {
		    Tcl_IncrRefCount(msg);
		Tcl_DecrRefCount(msg);
		}
		into->fields = NULL;
		into->nfields = 0;
		goto fail;
	    }
	}
	return into;
    }

    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, kind == TCLT_PRODUCT ? "prod<"
	    : isUnion ? "union<" : "sum<", TCL_AUTO_LENGTH);
    for (i = 0; i < n; i++) {
	if (fields[i].name != NULL) {
	    Tcl_DStringAppend(&ds, Tcl_GetString(fields[i].name),
		    TCL_AUTO_LENGTH);
	}
	Tcl_DStringAppend(&ds, ":", 1);
	if (fields[i].type != NULL) {
	    Tcl_DStringAppend(&ds, fields[i].type->name, TCL_AUTO_LENGTH);
	} else {
	    Tcl_DStringAppend(&ds, "\"", 1);
	    Tcl_DStringAppend(&ds, Tcl_GetString(fields[i].literal),
		    TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "\"", 1);
	}
	if (fields[i].defval != NULL) {
	    Tcl_DStringAppend(&ds, "=\"", 2);
	    Tcl_DStringAppend(&ds, Tcl_GetString(fields[i].defval),
		    TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "\"", 1);
	}
	if (fields[i].defcmd != NULL) {
	    Tcl_DStringAppend(&ds, "=[", 2);
	    Tcl_DStringAppend(&ds, Tcl_GetString(fields[i].defcmd),
		    TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "]", 1);
	}
	Tcl_DStringAppend(&ds, ";", 1);
    }
    Tcl_DStringAppend(&ds, ">", 1);
    hPtr = Tcl_CreateHashEntry(&d->canon, Tcl_DStringValue(&ds), &isNew);
    if (!isNew) {
	TclTypesFreeFields(fields, n);
	tp = (TclType *) Tcl_GetHashValue(hPtr);
    } else {
	tp = NewType(d, kind, Tcl_DStringValue(&ds));
	tp->fields = fields;
	tp->nfields = n;
	tp->sumMode = isUnion ? TCLT_SUM_UNION : TCLT_SUM_TAGGED;
	Tcl_SetHashValue(hPtr, tp);
    }
    Tcl_DStringFree(&ds);
    if (isUnion) {
	Tcl_Obj *msg = UnionOverlap(tp);

	if (msg != NULL) {
	    /* le type reste interné (inaccessible), l'erreur revient à
	     * chaque analyse */
	    if (interp != NULL) {
		Tcl_SetObjResult(interp, msg);
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNION", (char *) NULL);
	    } else {
		Tcl_IncrRefCount(msg);
		Tcl_DecrRefCount(msg);
	    }
	    return NULL;
	}
    }
    return tp;

  fail:
    TclTypesFreeFields(fields, n);
    return NULL;
}

static TclType *TypeParseMain(Tcl_Interp *interp, const char *text,
	Tcl_Size len);

/*
 * v18a : un membre s'écrit X/m. L'ancienne écriture S.v (variante) ou P.f
 * (champ) échoue comme un type inconnu : le message donne la nouvelle.
 */
TclType *
TclTypeParse(Tcl_Interp *interp, const char *text, Tcl_Size len)
{
    TclType *tp, *left;
    const char *dot;
    Tcl_Size k;
    Tcl_InterpState st;

    if (len < 0) {
	len = strlen(text);
    }
    tp = TypeParseMain(interp, text, len);
    if (tp != NULL || interp == NULL || len > 200
	    || (dot = (const char *) memchr(text, '.', len)) == NULL) {
	return tp;
    }
    for (dot = text + len - 1; dot > text && *dot != '.'; dot--) {
    }
    for (k = dot + 1 - text; k < len && (isalnum(UCHAR(text[k]))
	    || text[k] == '_' || (text[k] & 0x80)); k++) {
    }
    if (dot == text || k < len || dot + 1 == text + len) {
	return NULL;
    }
    st = Tcl_SaveInterpState(interp, TCL_ERROR);
    left = TypeParseMain(interp, text, dot - text);
    if (left != NULL && (left->kind == TCLT_SUM
	    || left->kind == TCLT_PRODUCT)) {
	char buf[128];
	Tcl_Size ml = len - (dot + 1 - text);

	if (ml < (Tcl_Size) sizeof(buf)) {
	    memcpy(buf, dot + 1, ml);
	    buf[ml] = '\0';
	    if (TclTypeFieldIndex(left, buf) >= 0) {
		Tcl_DiscardInterpState(st);
		ERR(interp, "OLDMEMBER", "a %s of a type is now written with "
			"\"/\": %.*s/%s", left->kind == TCLT_SUM ? "variant"
			: "field", (int) (dot - text), text, buf);
		return NULL;
	    }
	}
    }
    (void) Tcl_RestoreInterpState(interp, st);
    return NULL;
}

static TclType *
TypeParseMain(Tcl_Interp *interp, const char *text, Tcl_Size len)
{
    TypeEnv env;

    memset(&env, 0, sizeof(env));
    env.d = GetData(interp);
    if (len < 0) {
	len = strlen(text);
    }
    if (TclLabelIsOld(text, len)) {
	/* v18a : l'étiquette {nom:} s'écrit désormais {/nom} */
	Tcl_Size k;

	for (k = 0; k < len - 1 && (isalnum(UCHAR(text[k])) || text[k] == '_'
		|| (text[k] & 0x80)); k++) {
	}
	if (k == len - 1) {
	    ERR(interp, "OLDLABEL", "label {%.*s} is now written {/%.*s}",
		    (int) len, text, (int) len - 1, text);
	    return NULL;
	}
    }
    if (len > 1 && text[0] == '@') {
	/* v16y : une note d'instrument ({@trace}) n'est jamais un type, mais
	 * c'est un nom (une note), pas un caractère interdit (local). */
	Tcl_Size k;

	for (k = 1; k < len && (isalnum(UCHAR(text[k])) || text[k] == '_'
		|| (text[k] & 0x80)); k++) {
	}
	if (k == len) {
	    ERR(interp, "UNKNOWN", "\"%.*s\" is an instrument note, not a "
		    "type", (int) len, text);
	    return NULL;
	}
    }
    if ((len > 2 && text[0] == '*' && text[1] == '(')
	    || (len > 3 && text[0] == '&' && text[1] == '*' && text[2] == '(')) {
	/* Le nom d'un lien déjà construit (il peut contenir un nom canonique
	 * anonyme, list($n)<sec>, qui ne s'écrit pas) : on le retrouve tel quel. */

	Tcl_DString ds;
	Tcl_HashEntry *hPtr;

	Tcl_DStringInit(&ds);
	Tcl_DStringAppend(&ds, text, len);
	hPtr = Tcl_FindHashEntry(&env.d->canon, Tcl_DStringValue(&ds));
	Tcl_DStringFree(&ds);
	if (hPtr != NULL) {
	    return (TclType *) Tcl_GetHashValue(hPtr);
	}
    }
    /*
     * Mémo des textes déjà analysés ({point}p reconstruit à chaque appel
     * son texte d'annotation : TclTypeParse le recompilait à chaque fois).
     * Valable tant que les noms ne changent pas (gen) ; borné.
     */
    if (env.d != NULL && len > 0 && len < 200) {
	char key[248];
	Tcl_HashEntry *hPtr;
	int isNew, pre = 0;

	TclTypesSync(env.d);
	if (env.d->parsedGen != env.d->gen
		|| env.d->parsed.numEntries > 4096) {
	    Tcl_DeleteHashTable(&env.d->parsed);
	    Tcl_InitHashTable(&env.d->parsed, TCL_STRING_KEYS);
	    env.d->parsedGen = env.d->gen;
	}
	if (env.d->nNs > 0 && interp != NULL) {
	    /* v16u : le même texte se résout selon l'espace courant */
	    Namespace *ns = CtxNs(interp, env.d);

	    pre = snprintf(key, 48, "\2%" TCL_Z_MODIFIER "x.%" TCL_Z_MODIFIER "x\2", (size_t) ns->nsId,
		    (size_t) ns->resolverEpoch);
	}
	memcpy(key + pre, text, (size_t) len);
	key[pre + len] = '\0';
	if (memchr(text, '\0', (size_t) len) == NULL) {
	    hPtr = Tcl_FindHashEntry(&env.d->parsed, key);
	    if (hPtr != NULL) {
		return (TclType *) Tcl_GetHashValue(hPtr);
	    }
	    if (TclCompileType(interp, text, len, &env) != TCL_OK) {
		return NULL;
	    }
	    if (env.result != NULL && env.d->parsedGen == env.d->gen) {
		hPtr = Tcl_CreateHashEntry(&env.d->parsed, key, &isNew);
		Tcl_SetHashValue(hPtr, env.result);
	    }
	    return env.result;
	}
    }
    if (TclCompileType(interp, text, len, &env) != TCL_OK) {
	return NULL;
    }
    return env.result;
}

/* --------------------------------------------------------------------
 * Cast et conversions (§5, §7)
 * -------------------------------------------------------------------- */

static Tcl_Obj *
TruncateToInt(Tcl_Interp *interp, Tcl_Obj *v)
{
    void *clientData;
    int type;
    double dbl;
    mp_int big;

    if (Tcl_GetNumberFromObj(interp, v, &clientData, &type) != TCL_OK) {
	return NULL;
    }
    switch (type) {
    case TCL_NUMBER_INT:
    case TCL_NUMBER_BIG:
	return Tcl_DuplicateObj(v);
    case TCL_NUMBER_DOUBLE:
	dbl = *(const double *) clientData;
	if (isnan(dbl) || isinf(dbl)) {
	    break;
	}
	dbl = trunc(dbl);		/* vers zéro : -1.9 donne -1 */
	if (fabs(dbl) < 9.0e18) {
	    return Tcl_NewWideIntObj((Tcl_WideInt) dbl);
	}
	if (Tcl_InitBignumFromDouble(interp, dbl, &big) != TCL_OK) {
	    return NULL;
	}
	return Tcl_NewBignumObj(&big);
    default:
	break;
    }
    ERR(interp, "CAST", "can't convert \"%s\" to an integer",
	    Tcl_GetString(v));
    return NULL;
}

static Tcl_Obj *
ApplyConvert(Tcl_Interp *interp, Tcl_Obj *lambda, Tcl_Obj *content)
{
    Tcl_Obj *argv[3];
    Tcl_Obj *res;
    int i, rc;

    argv[0] = Tcl_NewStringObj("apply", 5);
    argv[1] = lambda;
    argv[2] = content;
    for (i = 0; i < 3; i++) {
	Tcl_IncrRefCount(argv[i]);
    }
    rc = Tcl_EvalObjv(interp, 3, argv, 0);
    for (i = 0; i < 3; i++) {
	Tcl_DecrRefCount(argv[i]);
    }
    if (rc != TCL_OK) {
	return NULL;
    }
    res = Tcl_DuplicateObj(Tcl_GetObjResult(interp));
    return res;
}

/* --------------------------------------------------------------------
 * Règles de famille : type convert grandeur grandeur {{x de vers} ...}
 * -------------------------------------------------------------------- */

/* Le premier type de la chaîne de bases qui appartient à une famille. */
static TclType *
FamilyOf(TclType *tp)
{
    int depth;

    for (depth = 0; tp != NULL && depth < 64; tp = tp->under, depth++) {
	if (tp->family != NULL) {
	    return tp;
	}
    }
    return NULL;
}

/* Même famille et mêmes paramètres : la même instance (couple et energie
 * sur grandeur(M.L2.T-2)) ; ce n'est pas un changement d'unité. */
static int
SameInstance(TclType *a, TclType *b)
{
    return a->family == b->family && strcmp(Tcl_GetString(a->familyArgs),
	    Tcl_GetString(b->familyArgs)) == 0;
}

/*
 * Les paramètres de l'instance fi, comme valeur du produit anonyme de sa
 * famille : {string}dim, {double}f = 1.0 donne {{string}dim; {double}f}.
 * Un paramètre {type}T ou {cmd}c est un champ string (son nom canonique) ;
 * les autres gardent leur type s'il est int, double ou string.
 */
static Tcl_Obj *
FamilyParams(Tcl_Interp *interp, TclType *fi)
{
    TypeGeneric *g = fi->family;
    Tcl_Obj *copy, *res;
    int variant = -1;
    Tcl_Size i;

    if (g->paramsType == NULL) {
	Tcl_DString ds;

	Tcl_DStringInit(&ds);
	Tcl_DStringAppend(&ds, "{", 1);
	for (i = 0; i < g->nparams; i++) {
	    const TypeParam *pp = &g->params[i];
	    const char *tn = "string";

	    if (!pp->isType && !pp->isCmd && pp->type != NULL
		    && pp->type->reserved && (strcmp(pp->type->name, "int") == 0
		    || strcmp(pp->type->name, "double") == 0)) {
		tn = pp->type->name;
	    }
	    Tcl_DStringAppend(&ds, i > 0 ? "; {" : "{", TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, tn, TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "}", 1);
	    Tcl_DStringAppend(&ds, Tcl_GetString(pp->name), TCL_AUTO_LENGTH);
	}
	Tcl_DStringAppend(&ds, "}", 1);
	g->paramsType = TclTypeParse(interp, Tcl_DStringValue(&ds),
		Tcl_DStringLength(&ds));
	Tcl_DStringFree(&ds);
	if (g->paramsType == NULL) {
	    return NULL;
	}
    }
    copy = Tcl_DuplicateObj(fi->familyArgs);
    Tcl_IncrRefCount(copy);
    if (TclTypeComplete(interp, g->paramsType, copy, -1, &variant)
	    != TCL_OK) {
	Tcl_DecrRefCount(copy);
	return NULL;
    }
    res = TclNewAnnotated(interp, g->paramsType, variant, copy);
    Tcl_DecrRefCount(copy);
    return res;
}

/*
 * Appelle la règle : apply lambda contenu ?de? ?vers?. Rend TCL_OK
 * (*resPtr, objet neuf), TCL_CONTINUE (« règle non applicable ») ou
 * TCL_ERROR.
 */
static int
ApplyFamily(Tcl_Interp *interp, Tcl_Obj *lambda, Tcl_Obj *content,
	TclType *fi, TclType *ti, Tcl_Obj **resPtr)
{
    Tcl_Obj *argv[5];
    int argc = 0, i, rc;

    argv[argc++] = Tcl_NewStringObj("apply", 5);
    argv[argc++] = lambda;
    argv[argc++] = content;
    if (fi != NULL) {
	if ((argv[argc] = FamilyParams(interp, fi)) == NULL) {
	    TclDiscard(argv[0]);
	    return TCL_ERROR;
	}
	argc++;
    }
    if (ti != NULL) {
	if ((argv[argc] = FamilyParams(interp, ti)) == NULL) {
	    for (i = 3; i < argc; i++) {
		TclDiscard(argv[i]);
	    }
	    TclDiscard(argv[0]);
	    return TCL_ERROR;
	}
	argc++;
    }
    for (i = 0; i < argc; i++) {
	Tcl_IncrRefCount(argv[i]);
    }
    rc = Tcl_EvalObjv(interp, argc, argv, 0);
    for (i = 0; i < argc; i++) {
	Tcl_DecrRefCount(argv[i]);
    }
    if (rc == TCL_OK) {
	*resPtr = Tcl_DuplicateObj(Tcl_GetObjResult(interp));
	return TCL_OK;
    }
    if (rc == TCL_CONTINUE) {
	Tcl_ResetResult(interp);
	return TCL_CONTINUE;
    }
    return TCL_ERROR;
}


/*
 * v17d : le lecteur d'une valeur NUE (ou seulement notée) pour tp, le même
 * pour set, type cast et les arguments (étape 4 de PISTES-any-string § 6) :
 *
 *   - tp nominal, avec une règle depuis son type sous-jacent (type convert
 *     string Jour) : c'est sa validation ; lecture native comme le
 *     sous-jacent, puis la règle, puis la lecture native de tp ;
 *   - sinon la lecture native de tp ; si elle échoue et qu'une règle depuis
 *     la valeur nue existe (type convert any T, ou string T : toute valeur
 *     se lit en chaîne), la règle, puis la lecture native.
 *
 * content est privé (modifiable). Une règle qui relit une valeur nue du
 * même type n'est pas rappelée (pas de récursion).
 */
#define BARE_RULE_DEPTH 16
static const TclType *bareRuleStack[BARE_RULE_DEPTH];
static int bareRuleTop = 0;		/* (un interpréteur, un thread) */

static Tcl_Obj *
FindRule(TypeData *d, const char *from, const char *to)
{
    char key[512];
    Tcl_HashEntry *hPtr;

    if (d->converts.numEntries == 0) {
	return NULL;			/* aucune règle : pas de clé à former */
    }
    snprintf(key, sizeof(key), "%s\1%s", from, to);
    hPtr = Tcl_FindHashEntry(&d->converts, key);
    return hPtr != NULL ? (Tcl_Obj *) Tcl_GetHashValue(hPtr) : NULL;
}

static int
ApplyBareRule(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *rule,
	Tcl_Obj *content)
{
    Tcl_Obj *res;
    Tcl_Size len;
    const char *s;

    if (bareRuleTop >= BARE_RULE_DEPTH) {
	ERR(interp, "CAST", "type convert rules nested too deeply for %s",
		tp->name);
	return TCL_ERROR;
    }
    {
	/* la règle reçoit une copie : content reste à nous seuls */
	Tcl_Obj *arg = Tcl_DuplicateObj(content);

	Tcl_IncrRefCount(arg);
	bareRuleStack[bareRuleTop++] = tp;
	res = ApplyConvert(interp, rule, arg);
	bareRuleTop--;
	Tcl_DecrRefCount(arg);
    }
    if (res == NULL) {
	return TCL_ERROR;
    }
    if (TclIsAnnotated(res)) {
	Tcl_Obj *c = TCL_ANNOT_CONTENT(res);

	s = Tcl_GetStringFromObj(c, &len);
    } else {
	s = Tcl_GetStringFromObj(res, &len);
    }
    Tcl_SetStringObj(content, s, len);
    TclDiscard(res);
    return TCL_OK;
}

/*
 * 23/11 : le registre des spécialisations. Une déclaration fait monter la
 * génération : chaque type refait son choix à son prochain usage (les types
 * déjà définis profitent d'une bibliothèque chargée après eux).
 */
int
TclTypesRegisterOps(Tcl_Interp *interp, const TclTypeSpec *spec)
{
    TypeData *d = GetData(interp);

    if (d == NULL || spec == NULL || spec->match == NULL
	    || spec->ops == NULL || spec->version != TCL_TYPE_OPS_VERSION
	    || spec->ops->version != TCL_TYPE_OPS_VERSION) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type ops \"%s\": "
		    "version %d expected", (spec && spec->name) ? spec->name
		    : "?", TCL_TYPE_OPS_VERSION));
	}
	return TCL_ERROR;
    }
    if (d->nSpecs == d->capSpecs) {
	d->capSpecs = d->capSpecs ? 2 * d->capSpecs : 8;
	d->specs = (TclTypeSpec *) Tcl_Realloc(d->specs,
		d->capSpecs * sizeof(TclTypeSpec));
    }
    d->specs[d->nSpecs++] = *spec;
    d->opsGen++;
    return TCL_OK;
}

/*
 * Mode de contrôle (variable d'environnement TCL_TYPE_OPS) : "off", aucune
 * spécialisation ; "check", la spécialisation ET le chemin général, comparés
 * (texte et type) ; un écart est écrit sur stderr et le résultat général
 * l'emporte. Lu une fois.
 */
int
TclTypeOpsMode(void)
{
    static int mode = -1;

    if (mode < 0) {
	const char *e = getenv("TCL_TYPE_OPS");

	mode = (e == NULL) ? TCL_TYPE_OPS_ON : strcmp(e, "off") == 0
		? TCL_TYPE_OPS_OFF : strcmp(e, "check") == 0
		? TCL_TYPE_OPS_CHECK : TCL_TYPE_OPS_ON;
    }
    return mode;
}

/* Compare la valeur d'une spécialisation (OPS) à celle du chemin général
 * (GEN) ; 1 si égales. */
int
TclTypeOpsSame(const char *where, Tcl_Obj *ops, Tcl_Obj *gen)
{
    TclType *t1 = NULL, *t2 = NULL;
    int same;

    if (ops == NULL || gen == NULL) {
	same = (ops == gen);
    } else {
	TclAnnotInfo(ops, NULL, &t1, NULL, NULL);
	TclAnnotInfo(gen, NULL, &t2, NULL, NULL);
	same = (t1 == t2) && strcmp(Tcl_GetString(ops), Tcl_GetString(gen)) == 0;
    }
    if (!same) {
	fprintf(stderr, "type ops %s : \"%s\" (%s) au lieu de \"%s\" (%s)\n",
		where, ops ? Tcl_GetString(ops) : "NULL", t1 ? t1->name : "-",
		gen ? Tcl_GetString(gen) : "NULL", t2 ? t2->name : "-");
    }
    return same;
}

const TclTypeOps *
TclTypeOpsOf(const TclType *tp)
{
    TypeData *d;
    TclType *t = (TclType *) tp;
    Tcl_Size k;
    int best = 0, found = 0;

    if (tp == NULL || (d = tp->owner) == NULL || d->dead
	    || TclTypeOpsMode() == TCL_TYPE_OPS_OFF) {
	return NULL;
    }
    if (t->opsGen == d->opsGen) {
	return t->ops;
    }
    t->ops = NULL;
    for (k = 0; k < d->nSpecs; k++) {
	const TclTypeSpec *sp = &d->specs[k];

	if ((!found || sp->priority > best)
		&& sp->match(d->interp, tp, sp->clientData)) {
	    t->ops = sp->ops;
	    best = sp->priority;
	    found = 1;
	}
    }
    t->opsGen = d->opsGen;
    return t->ops;
}

/*
 * 23/11 : l'entrée des bibliothèques externes (version simplifiée, TIP 764).
 * Une extension la trouve par Tcl_GetAssocData(interp, "tclTypesOps", NULL)
 * (tclTypesOps.h) : la déclaration des spécialisations, la lecture d'un
 * type (opaque) et la fabrication d'une valeur typée.
 */
static int ExtKind(const TclType *tp) { return (int) tp->kind; }
static const char *ExtName(const TclType *tp) { return tp->name; }
static const TclType *ExtElem(const TclType *tp) { return tp->elem; }
static Tcl_Size ExtNFields(const TclType *tp)
{
    return tp->kind == TCLT_PRODUCT ? tp->nfields : 0;
}
static const char *ExtFieldName(const TclType *tp, Tcl_Size f)
{
    return (f >= 0 && f < ExtNFields(tp) && tp->fields[f].name)
	    ? Tcl_GetString(tp->fields[f].name) : NULL;
}
static const TclType *ExtFieldType(const TclType *tp, Tcl_Size f)
{
    return (f >= 0 && f < ExtNFields(tp)) ? tp->fields[f].type : NULL;
}
static Tcl_Obj *ExtWrap(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *c)
{
    (void) interp;
    return TclAnnotWrapType(c, tp);
}

static const TclTypesOpsApi typesOpsApi = {
    TCL_TYPE_OPS_VERSION,
    TclTypesRegisterOps,
    ExtKind, ExtName, ExtElem, ExtNFields, ExtFieldName, ExtFieldType,
    ExtWrap
};

const char *
TclTypeOpsName(const TclType *tp)
{
    const TclTypeOps *ops = TclTypeOpsOf(tp);

    return (ops != NULL && ops->name != NULL) ? ops->name : NULL;
}

/* 23/11 : une règle type convert s'applique-t-elle à une valeur nue de
 * type tp (any T, string T, ou la validation d'un nominal) ? */
int
TclTypeHasBareRule(Tcl_Interp *interp, const TclType *tp)
{
    TypeData *d;

    if (interp == NULL || tp == NULL) {
	return 0;
    }
    d = GetData(interp);
    if (d->converts.numEntries == 0) {
	return 0;
    }
    return (tp->nominal && tp->under != NULL
	    && FindRule(d, tp->under->name, tp->name) != NULL)
	    || FindRule(d, "any", tp->name) != NULL
	    || FindRule(d, "string", tp->name) != NULL;
}

int
TclTypeCompleteBare(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *content,
	int variantHint, int *variantOut)
{
    TypeData *d;
    Tcl_Obj *rule;
    int i, rc;
    Tcl_InterpState st;

    if (interp == NULL || tp == NULL || TclTypeIsAny(tp)) {
	return TclTypeComplete(interp, tp, content, variantHint, variantOut);
    }
    for (i = 0; i < bareRuleTop; i++) {
	if (bareRuleStack[i] == tp) {
	    return TclTypeComplete(interp, tp, content, variantHint,
		    variantOut);	/* déjà dans sa règle */
	}
    }
    d = GetData(interp);
    if (tp->nominal && tp->under != NULL
	    && (rule = FindRule(d, tp->under->name, tp->name)) != NULL) {
	/* la validation du nominal */
	if (TclTypeComplete(interp, tp->under, content, -1, NULL) != TCL_OK
		|| ApplyBareRule(interp, tp, rule, content) != TCL_OK) {
	    return TCL_ERROR;
	}
	return TclTypeComplete(interp, tp, content, variantHint, variantOut);
    }
    rule = FindRule(d, "any", tp->name);
    if (rule == NULL) {
	rule = FindRule(d, "string", tp->name);
    }
    if (rule == NULL) {
	return TclTypeComplete(interp, tp, content, variantHint, variantOut);
    }
    st = Tcl_SaveInterpState(interp, TCL_OK);
    rc = TclTypeComplete(interp, tp, content, variantHint, variantOut);
    if (rc == TCL_OK) {
	Tcl_DiscardInterpState(st);
	return TCL_OK;
    }
    Tcl_RestoreInterpState(interp, st);
    if (ApplyBareRule(interp, tp, rule, content) != TCL_OK) {
	return TCL_ERROR;		/* le message de la règle */
    }
    return TclTypeComplete(interp, tp, content, variantHint, variantOut);
}

/*
 * Cast de "src" (valeur typée, ou chaîne ordinaire) vers "target".
 * Ordre : même type ; conversion déclarée ; nominal <-> sous-jacent ;
 * conversions intégrées entre int, double et string ; variante d'une
 * somme ; sinon erreur. Ne modifie jamais src.
 */
static int IntDoubleExact(Tcl_Obj *content, double dbl);
static int TypeCastEx(Tcl_Interp *interp, Tcl_Obj *src, TclType *target,
	int implicit, Tcl_Obj **resultPtr);

int
TclTypeCast(Tcl_Interp *interp, Tcl_Obj *src, TclType *target,
	Tcl_Obj **resultPtr)
{
    return TypeCastEx(interp, src, target, 0, resultPtr);
}

/*
 * v17d : la résolution implicite d'une valeur TYPÉE (set, contrat,
 * argument d'une procédure) : le même type, l'élargissement
 * (TclTypeEnters : int -> double, Celsius -> double), la lecture d'une
 * union, la variante d'une somme qui a exactement son type. Les règles
 * (type convert) et les conversions intégrées (troncature, nominal <-
 * base, lecture d'un produit en liste) restent explicites : type cast,
 * {T}$x (ANNOTATIONS § 5.6). TCL_CONTINUE, sans message, quand rien ne
 * s'applique.
 */
int
TclTypeCastImplicit(Tcl_Interp *interp, Tcl_Obj *src, TclType *target,
	Tcl_Obj **resultPtr)
{
    return TypeCastEx(interp, src, target, 1, resultPtr);
}

/*
 * v18h : une annotation reçue par un constructeur, sur une valeur typée
 * d'un autre type : ce que TclTypeCastImplicit accepte, plus les
 * conversions intégrées qui ne changent pas la chaîne (un nominal reçoit
 * sa base, une liste structurelle devient un nominal de liste, une valeur
 * se lit comme chaîne). Jamais une règle (type convert), jamais une
 * troncature : TCL_CONTINUE, à l'appelant de dire type cast.
 */
int
TclTypeCastAnnot(Tcl_Interp *interp, Tcl_Obj *src, TclType *target,
	Tcl_Obj **resultPtr)
{
    int rc = TypeCastEx(interp, src, target, 1, resultPtr);

    if (rc != TCL_CONTINUE) {
	return rc;
    }
    return TypeCastEx(interp, src, target, 2, resultPtr);
}

static int
TypeCastEx(Tcl_Interp *interp, Tcl_Obj *src, TclType *target, int implicit,
	Tcl_Obj **resultPtr)
{
    TypeData *d = GetData(interp);
    Tcl_Obj *content, *res = NULL;
    TclType *from = NULL;
    int variant = -1, outVariant = -1, kind;
    Tcl_HashEntry *hPtr;
    char key[256];
    Tcl_Size i;
    int annot = 0;

    if (implicit == 2) {
	annot = 1;			/* v18h : TclTypeCastAnnot */
	implicit = 0;
    }

    if (TclTypeIsAny(target)) {
	/* v17e : any, un méta-type : la valeur telle quelle, si son état y
	 * est (l'identité) */
	if (TclTypeMetaCheck(interp, target, src) != TCL_OK) {
	    return TCL_ERROR;
	}
	*resultPtr = src;
	return TCL_OK;
    }
    kind = TclAnnotInfo(src, &content, &from, &variant, NULL);
    if (kind == 2) {
	ERR(interp, "CAST", "cannot cast an unresolved annotation");
	return TCL_ERROR;
    }
    if (kind == 0) {
	content = src;
    }
    if (from == target) {
	*resultPtr = src;
	return TCL_OK;
    }
    if (from != NULL && from->variantOf != NULL
	    && from->variantOf == target) {
	/* v18b : S/v vers S : la même valeur, de variante v */
	*resultPtr = TclNewAnnotated(interp, target, (int) from->variantIdx,
		content);
	return TCL_OK;
    }
    if (target->variantOf != NULL && from != NULL && variant >= 0
	    && (from == target->variantOf
		|| from->variantOf == target->variantOf)) {
	/*
	 * v18b : une valeur de S vers S/v. Sa variante est v : elle y est
	 * (la charge restreinte se vérifie). Une autre : un cast écrit passe
	 * par la règle (type convert S/a S/v) ; implicite, c'est une erreur.
	 */
	TclType *root = target->variantOf;
	int vi = (int) target->variantIdx;
	Tcl_Obj *c = NULL;

	if (variant == vi) {
	    if (target->fields[vi].type != root->fields[vi].type
		    && TclTypeValidate(interp, target, content, vi, NULL)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    *resultPtr = TclNewAnnotated(interp, target, vi, content);
	    return TCL_OK;
	}
	if (implicit) {
	    ERR(interp, "VARIANT", "value \"%s\" is %s/%s, not %s",
		    Tcl_GetString(content), root->name,
		    MemberName(root, variant), target->name);
	    return TCL_ERROR;
	}
	if (TclTypeVariantConvert(interp, root, variant, content, vi, &c)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
	*resultPtr = TclNewAnnotated(interp, target, vi, c);
	TclDiscard(c);
	return TCL_OK;
    }
    if (from != NULL && from->kind == TCLT_SUM && !TclSumTagged(from)
	    && target->kind != TCLT_SUM && variant >= 0
	    && variant < from->nfields && from->fields[variant].type != NULL
	    && (target->kind != TCLT_STRING
		|| from->fields[variant].type->kind == TCLT_STRING)) {
	/*
	 * v17z : une somme se lit comme le type de sa variante (la
	 * projection) : le cast part de la charge, dans ce type.
	 */
	TclType *vt = from->fields[variant].type;
	Tcl_Obj *tmp;
	int rc;

	if (vt == target) {
	    *resultPtr = TclNewAnnotated(interp, vt, -1, content);
	    return (*resultPtr != NULL) ? TCL_OK : TCL_ERROR;
	}
	tmp = TclNewAnnotated(interp, vt, -1, content);
	if (tmp == NULL) {
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(tmp);
	rc = TypeCastEx(interp, tmp, target, annot ? 2 : implicit,
		resultPtr);
	if (rc == TCL_OK && *resultPtr == tmp) {
	    tmp->refCount--;		/* (rendu : la référence passe) */
	} else {
	    Tcl_DecrRefCount(tmp);
	}
	return rc;
    }
    if (from != NULL && TclTypeFamily(from) == TclTypeFamily(target)) {
	/*
	 * 24/11 : deux formes d'un même type (type def T DEF {-compact}F).
	 * Implicite : une forme entre dans sa base telle quelle (la
	 * disposition ne change rien pour Tcl) ; vers une forme, il faut un
	 * cast écrit (un contrat de disposition, pour le C). Écrit : la
	 * disposition change (cases <-> objets), les valeurs sont revérifiées.
	 */
	if (implicit) {
	    if (target == TclTypeFamily(target)) {
		*resultPtr = src;
		return TCL_OK;
	    }
	    return TCL_CONTINUE;
	}
	if (TclIsCompact(content) && !target->compactWanted) {
	    Tcl_Obj **ev;
	    Tcl_Size n;

	    if (TclListObjGetElements(interp, content, &n, &ev) != TCL_OK) {
		return TCL_ERROR;
	    }
	    res = Tcl_NewListObj(n, ev);	/* en objets */
	} else {
	    res = Tcl_DuplicateObj(content);
	}
	goto validate;
    }
    if (implicit && from != NULL && TclTypeEnters(target, from)) {
	implicit = 0;			/* élargissement : sans perte */
    }
    if (from != NULL && !TclTypeEnters(target, from)
	    && ((target->pred != NULL && target->predBase != NULL
	    && TclTypeEnters(target->predBase, from))
	    || (target->kind == TCLT_LIST && from->kind == TCLT_LIST
	    && target->elem != NULL && from->elem != NULL
	    && target->elem->pred != NULL && target->elem->predBase != NULL
	    && TclTypeEnters(target->elem->predBase, from->elem)))) {
	/*
	 * v18g : un T entre dans T((prédicat)) sans cast, le prédicat
	 * vérifié (le visa), comme pour set {T}x (TclTypedConformHint) :
	 * un argument et type cast suivent la même règle.
	 */
	res = Tcl_DuplicateObj(content);
	goto validate;
    }
    /*
     * Variante d'une somme dont le type est exactement celui de la source :
     * une valeur qui convient déjà n'est jamais convertie (v17d : avant
     * les règles).
     */
    if (target->kind == TCLT_SUM && from != NULL) {
	int found = -1, again = -1;

	for (i = 0; i < target->nfields; i++) {
	    if (target->fields[i].type == from) {
		if (found < 0) {
		    found = (int) i;
		} else if (again < 0) {
		    again = (int) i;
		}
	    }
	}
	if (found >= 0 && again >= 0 && TclSumStrict(target)) {
	    ERR(interp, "AMBIGUOUS", "a value of type %s fits variants %s and "
		    "%s of %s: write {/%s}value", from->name,
		    Tcl_GetString(target->fields[found].name),
		    Tcl_GetString(target->fields[again].name), target->name,
		    Tcl_GetString(target->fields[found].name));
	    return TCL_ERROR;
	}
	if (found >= 0) {
	    res = Tcl_DuplicateObj(content);
	    outVariant = found;
	    goto validate;
	}
    }
    if (implicit) {
	return TCL_CONTINUE;		/* v17d : les règles restent explicites */
    }
    if (annot) {
	if (from != NULL && TclTypeFamily(from) == TclTypeFamily(target)
		&& from != target) {
	    return TCL_CONTINUE;	/* deux formes : un cast écrit */
	}
    }
    /* Conversion déclarée par "type convert" (v18h : jamais pour une
     * annotation). */
    if (from != NULL && !annot) {
	snprintf(key, sizeof(key), "%s\1%s", from->name, target->name);
	hPtr = Tcl_FindHashEntry(&d->converts, key);
	if (hPtr != NULL) {
	    res = ApplyConvert(interp, (Tcl_Obj *) Tcl_GetHashValue(hPtr),
		    content);
	    goto validate;
	}
    }
    /* Nominal <-> une de ses bases (toute la chaîne) : même représentation. */
    if (from != NULL && !implicit) {
	const TclType *b;
	int depth;

	for (b = from, depth = 0; b != NULL && depth < 64; b = b->under,
		depth++) {
	    if (b == target) {
		break;
	    }
	}
	if (b == NULL) {
	    for (b = target, depth = 0; b != NULL && depth < 64;
		    b = b->under, depth++) {
		if (b == from) {
		    break;
		}
	    }
	}
	if (b != NULL) {
	    res = Tcl_DuplicateObj(content);
	    goto validate;
	}
    }
    /*
     * v16w : toute valeur se lit comme une chaîne ordinaire : son texte
     * (un littéral d'énumération, "v 5" d'une somme, un point...).
     */
    if (from != NULL && !implicit && TclTypeIsPlainString(target)) {
	res = Tcl_NewStringObj(Tcl_GetString(content), TCL_AUTO_LENGTH);
	goto validate;
    }
    /*
     * v16w : une union se lit comme le type de son alternative : sa valeur
     * est la charge. (Une somme balisée, jamais : sa variante se lit par
     * son chemin, $t(celsius), pour ne pas perdre ce qu'elle dit.)
     */
    if (from != NULL && from->kind == TCLT_SUM && target->kind != TCLT_SUM
	    && from->sumMode == TCLT_SUM_UNION && from->binTag == NULL) {
	int av = variant;

	if (av < 0) {
	    (void) TclTypeValidate(NULL, from, content, -1, &av);
	}
	if (av >= 0 && av < from->nfields && from->fields[av].type != NULL) {
	    Tcl_Obj *cur = TclNewAnnotated(interp, from->fields[av].type, -1,
		    content);
	    int crc;

	    Tcl_IncrRefCount(cur);
	    crc = TypeCastEx(interp, cur, target, annot ? 2 : implicit,
		    resultPtr);
	    if (crc == TCL_OK && *resultPtr == cur) {
		*resultPtr = TclNewAnnotated(interp, from->fields[av].type,
			-1, content);
	    }
	    Tcl_DecrRefCount(cur);
	    return crc;
	}
    }
    /*
     * Produit -> liste ou dict (cast de base de tout produit) : la liste de
     * ses champs, ou le dict nom -> champ. {list} et {dict} rendent les
     * champs nus (texte ordinaire) ; {list.any} et {dict.any} les rendent
     * annotés de leur type ; {list.T}, {list(N).T}, {dict.T} les valident
     * comme T. Pour une somme, on part de la variante active.
     */
    if (from != NULL && !implicit && (target->kind == TCLT_LIST
	    || target->kind == TCLT_DICT)) {
	const TclType *pt = from;
	Tcl_Obj *pc = content, **fv;
	Tcl_Size nf;

	if (TclSumTagged(pt)) {
	    /* v16w : "v charge" se lit comme la liste de ses deux mots */
	    res = Tcl_DuplicateObj(content);
	    goto validate;
	}
	if (pt->kind == TCLT_SUM && variant >= 0 && variant < (int) pt->nfields
		&& pt->fields[variant].type != NULL) {
	    pt = pt->fields[variant].type;
	}
	if (pt->kind == TCLT_PRODUCT
		&& Tcl_ListObjGetElements(NULL, pc, &nf, &fv) == TCL_OK
		&& nf == pt->nfields) {
	    int annotated = (target->elem != NULL && TclTypeIsAny(target->elem));

	    res = (target->kind == TCLT_LIST) ? Tcl_NewListObj(nf, NULL)
		    : Tcl_NewDictObj();
	    for (i = 0; i < nf; i++) {
		TclType *ft = pt->fields[i].type;
		Tcl_Obj *fc = TCL_ANNOT_CONTENT(fv[i]), *e;

		if (annotated && ft != NULL) {
		    int fvar = -1;

		    if (ft->kind == TCLT_SUM) {
			TclType *own = NULL;

			if (TclAnnotInfo(fv[i], NULL, &own, &fvar, NULL) != 1
				|| own != ft) {
			    fvar = -1;
			    (void) TclTypeValidate(NULL, ft, fc, -1, &fvar);
			}
		    }
		    e = TclNewAnnotated(interp, ft, fvar, fc);
		} else {
		    e = Tcl_DuplicateObj(fc);
		}
		if (target->kind == TCLT_LIST) {
		    Tcl_ListObjAppendElement(NULL, res, e);
		} else {
		    Tcl_Obj *k = pt->fields[i].name ? pt->fields[i].name
			    : Tcl_ObjPrintf("%" TCL_SIZE_MODIFIER "d", i);

		    Tcl_DictObjPut(NULL, res, k, e);
		}
	    }
	    goto validate;
	}
    }
    /*
     * Liste -> liste, dict -> dict, quand l'un des deux côtés au moins est
     * structurel (polygone -> list.point, list(4).point, list) : même
     * contenu, revalidé pour la cible. Deux nominaux sans lien restent
     * refusés plus bas. {list} rend les éléments nus ; {list.any} les rend
     * annotés du type d'élément de la source.
     */
    if (from != NULL && !implicit && from->kind == target->kind
	    && (target->kind == TCLT_LIST || target->kind == TCLT_DICT)
	    && !(from->nominal && target->nominal)) {
	Tcl_Obj **ev;
	Tcl_Size ne;
	int annotated = (target->elem != NULL && TclTypeIsAny(target->elem));

	if (target->kind == TCLT_LIST && !annotated
		&& (res = TclCompactCast(target, content)) != NULL) {
	    goto validate;		/* écrit directement en cases */
	}
	if (target->kind == TCLT_LIST
		&& Tcl_ListObjGetElements(NULL, content, &ne, &ev) == TCL_OK) {
	    res = Tcl_NewListObj(ne, NULL);
	    for (i = 0; i < ne; i++) {
		Tcl_Obj *e;

		if (annotated) {
		    e = TclIsAnnotated(ev[i]) || from->elem == NULL
			    || TclTypeIsAny(from->elem)
			    ? Tcl_DuplicateObj(ev[i])
			    : TclNewAnnotated(interp, from->elem, -1, ev[i]);
		} else {
		    e = Tcl_DuplicateObj(TCL_ANNOT_CONTENT(ev[i]));
		}
		Tcl_ListObjAppendElement(NULL, res, e);
	    }
	    goto validate;
	}
	if (target->kind == TCLT_DICT) {
	    res = Tcl_DuplicateObj(content);
	    goto validate;
	}
    }
    /*
     * Règle de FAMILLE (type convert grandeur grandeur ...), entre deux
     * instances différentes : un changement d'unité. Deux nominaux sur la
     * même instance (couple, energie) ne relèvent pas de la règle.
     */
    if (from != NULL) {
	TclType *fi = FamilyOf(from), *ti = FamilyOf(target);

	if ((fi != NULL || ti != NULL)
		&& !(fi != NULL && ti != NULL && SameInstance(fi, ti))) {
	    char fk[3][160], tk[3][160];
	    int nf = 0, nt = 0, a, b, frc;
	    Tcl_DString fkey;

	    if (fi != NULL) {
		snprintf(fk[nf++], sizeof(fk[0]), "@%s", fi->family->name);
	    }
	    snprintf(fk[nf++], sizeof(fk[0]), "%s", from->name);
	    snprintf(fk[nf++], sizeof(fk[0]), "%s",
		    TclTypeGenericOf(from)->name);
	    if (ti != NULL) {
		snprintf(tk[nt++], sizeof(tk[0]), "@%s", ti->family->name);
	    }
	    snprintf(tk[nt++], sizeof(tk[0]), "%s", target->name);
	    snprintf(tk[nt++], sizeof(tk[0]), "%s",
		    TclTypeGenericOf(target)->name);
	    for (a = 0; a < nf; a++) {
		for (b = 0; b < nt; b++) {
		    if (fk[a][0] != '@' && tk[b][0] != '@') {
			continue;	/* pas une règle de famille */
		    }
		    Tcl_DStringInit(&fkey);
		    Tcl_DStringAppend(&fkey, fk[a], TCL_AUTO_LENGTH);
		    Tcl_DStringAppend(&fkey, "\1", 1);
		    Tcl_DStringAppend(&fkey, tk[b], TCL_AUTO_LENGTH);
		    hPtr = Tcl_FindHashEntry(&d->converts,
			    Tcl_DStringValue(&fkey));
		    Tcl_DStringFree(&fkey);
		    if (hPtr == NULL) {
			continue;
		    }
		    frc = ApplyFamily(interp, (Tcl_Obj *) Tcl_GetHashValue(hPtr),
			    content, fk[a][0] == '@' ? fi : NULL,
			    tk[b][0] == '@' ? ti : NULL, &res);
		    if (frc == TCL_OK) {
			goto validate;
		    }
		    if (frc == TCL_ERROR) {
			return TCL_ERROR;
		    }
		}
	    }
	}
    }

    /*
     * Pas de règle spécifique : on se ramène aux types GÉNÉRIQUES. D'abord
     * une conversion déclarée entre eux, puis les conversions intégrées
     * entre scalaires.
     */
    if (from != NULL) {
	const TclType *gf = TclTypeGenericOf(from);
	const TclType *gt = TclTypeGenericOf(target);

	if (gf != from || gt != target) {
	    snprintf(key, sizeof(key), "%s\1%s", gf->name, gt->name);
	    hPtr = Tcl_FindHashEntry(&d->converts, key);
	    if (hPtr != NULL) {
		res = ApplyConvert(interp,
			(Tcl_Obj *) Tcl_GetHashValue(hPtr), content);
		goto validate;
	    }
	}
    }
    if (implicit) {
	return TCL_CONTINUE;		/* rien d'implicite : à l'appelant */
    }
    /*
     * Deux nominaux d'auteur sans lien (mm et kg, mm et px) : seule une
     * conversion déclarée les relie. Les conversions intégrées ne valent
     * que si l'un des deux côtés est structurel (mm -> int, double -> mm).
     */
    if (from != NULL && from->nominal && !from->refine && target->nominal
	    && !target->refine) {
	if (annot) {
	    return TCL_CONTINUE;	/* v18h : l'appelant dit type cast */
	}
	ERR(interp, "CAST", "unknown way to cast the value from %s to %s",
		from->name, target->name);
	return TCL_ERROR;
    }
    /* Conversions intégrées entre scalaires. */
    {
	TclTypeKind fk = (from != NULL) ? from->kind : TCLT_STRING;

	if ((fk == TCLT_INT || fk == TCLT_DOUBLE || fk == TCLT_STRING)
		&& (target->kind == TCLT_INT || target->kind == TCLT_DOUBLE
		    || target->kind == TCLT_STRING)) {
	    if (target->kind == TCLT_INT && fk == TCLT_DOUBLE) {
		res = TruncateToInt(interp, content);
		if (res == NULL) {
		    return TCL_ERROR;
		}
	    } else if (target->kind == TCLT_DOUBLE && fk == TCLT_INT) {
		double dbl;

		if (Tcl_GetDoubleFromObj(interp, content, &dbl) != TCL_OK) {
		    return TCL_ERROR;
		}
		if (!(target->reserved && strcmp(target->name, "inexact") == 0)
			&& !IntDoubleExact(content, dbl)) {
		    /* v17z : exact, ou une erreur ; l'arrondi se demande */
		    ERR(interp, "INEXACT", "the integer %s has no exact double "
			    "(beyond 2^53): to round it, cast it to inexact "
			    "(type cast inexact $n)", Tcl_GetString(content));
		    return TCL_ERROR;
		}
		res = Tcl_NewDoubleObj(dbl);
	    } else if (target->kind == TCLT_STRING) {
		res = Tcl_NewStringObj(Tcl_GetString(content), TCL_AUTO_LENGTH);
	    } else {
		res = Tcl_DuplicateObj(content);	/* INT<-INT, STRING<-... */
	    }
	    goto validate;
	}
    }
    if (from != NULL && TclSumTagged(from) && target->kind != TCLT_SUM) {
	int sv = TclSumDecode(from, content, NULL);

	if (sv >= 0 && from->fields[sv].type != NULL) {
	    /* v16w : la variante se lit par son nom, pas en silence */
	    ERR(interp, "CAST", "a value of the sum %s is not of type %s: it is "
		    "\"%s\" then its value; read that value by its path, as "
		    "$v(%s)", from->name, target->name,
		    Tcl_GetString(from->fields[sv].name),
		    Tcl_GetString(from->fields[sv].name));
	    return TCL_ERROR;
	}
    }
    ERR(interp, "CAST", "unknown way to cast the value from %s to %s",
	    from ? from->name : "string", target->name);
    return TCL_ERROR;

  validate:
    if (res == NULL) {
	return TCL_ERROR;
    }
    if (annot && strcmp(Tcl_GetString(res), Tcl_GetString(content)) != 0) {
	TclDiscard(res);		/* v18h : la chaîne changerait */
	return TCL_CONTINUE;
    }
    if (TclTypeComplete(interp, target, res, outVariant, &variant)
	    != TCL_OK) {
	TclDiscard(res);
	return TCL_ERROR;
    }
    *resultPtr = TclNewAnnotated(interp, target, variant, res);
    TclDiscard(res);
    return TCL_OK;
}

/*
 * D'une variante à une autre de la même somme : le contenu de la variante
 * "from" lu comme variante "to". Dans l'ordre : une règle "type convert
 * S.from S.to" ; refus si les deux variantes ont la même forme (un cast
 * identité dirait qu'un celsius est un fahrenheit) ; sinon le cast
 * ordinaire du type de "from" vers celui de "to". *resPtr : contenu neuf,
 * valide pour "to" (sans annotation).
 */
/* v17z : une valeur de type from (un int) qui entre dans tp (un double, pas
 * inexact) : exacte, ou une erreur. */
int
TclTypeIntToDoubleCheck(Tcl_Interp *interp, const TclType *tp,
	const TclType *from, Tcl_Obj *content)
{
    double dbl;

    if (tp == NULL || from == NULL || tp->kind != TCLT_DOUBLE
	    || from->kind != TCLT_INT
	    || (tp->reserved && strcmp(tp->name, "inexact") == 0)) {
	return TCL_OK;
    }
    content = TCL_ANNOT_CONTENT(content);
    if (Tcl_GetDoubleFromObj(NULL, content, &dbl) != TCL_OK
	    || IntDoubleExact(content, dbl)) {
	return TCL_OK;
    }
    ERR(interp, "INEXACT", "the integer %s has no exact double (beyond "
	    "2^53): to round it, cast it to inexact (type cast inexact $n)",
	    Tcl_GetString(content));
    return TCL_ERROR;
}

/* v17z : le double dbl vaut-il exactement l'entier content ? */
static int
IntDoubleExact(Tcl_Obj *content, double dbl)
{
    void *cd;
    int nt;
    char buf[400];
    Tcl_Obj *big = NULL;
    int same;

    if (fabs(dbl) < 9007199254740992.0) {
	return 1;			/* sous 2^53 : tout entier y est exact */
    }
    if (Tcl_GetNumberFromObj(NULL, content, &cd, &nt) != TCL_OK) {
	return 1;			/* (le message viendra d'ailleurs) */
    }
    if (isinf(dbl) || isnan(dbl)) {
	return 0;
    }
    snprintf(buf, sizeof(buf), "%.0f", dbl);
    if (nt == TCL_NUMBER_INT) {
	char wb[32];

	snprintf(wb, sizeof(wb), "%" TCL_LL_MODIFIER "d",
		(long long) *(Tcl_WideInt *) cd);
	return strcmp(wb, buf) == 0;
    }
    if (nt != TCL_NUMBER_BIG) {
	return 1;
    }
    {
	mp_int bi;

	if (Tcl_GetBignumFromObj(NULL, content, &bi) != TCL_OK) {
	    return 1;
	}
	big = Tcl_NewBignumObj(&bi);
	Tcl_IncrRefCount(big);
	same = (strcmp(Tcl_GetString(big), buf) == 0);
	Tcl_DecrRefCount(big);
	return same;
    }
}

/*
 * v17z : type include U T : toute valeur de T entre dans U sans cast, sans
 * vérification qui puisse échouer, et reste égale à elle-même (au sens de
 * ==). Voir doc/CONCEPTION-sommes-num.md, section 4.
 */
static int TypeIncludes(const TclType *u, const TclType *t, int depth);
static int MayOverlap(const TclType *a, const TclType *b, int depth);

static int
PlainString(const TclType *u)
{
    return u->kind == TCLT_STRING && !u->refine && !u->nominal
	    && u->binKind == TCLBIN_NONE && u->pred == NULL;
}

static int
TypeIncludes(const TclType *u, const TclType *t, int depth)
{
    Tcl_Size i, j;

    if (u == NULL || t == NULL || depth > 64) {
	return 0;
    }
    if (u == t || TclTypeIsAny(u) || PlainString(u)) {
	return 1;
    }
    if (t->formOf != NULL && t->formOf == u) {
	return 1;			/* une forme de U est un U */
    }
    if (t->kind == TCLT_SUM && u->kind == TCLT_SUM) {
	/* chaque variante de T, sous son nom, dans U, charge incluse ;
	 * chaque littéral de T parmi ceux de U */
	if (u->variantOf != NULL && t->variantOf == NULL) {
	    return 0;			/* v18b : S n'entre pas dans S/v */
	}
	for (i = 0; i < t->nfields; i++) {
	    const TclTypeField *f = &t->fields[i];
	    int found = 0;

	    if (t->variantOf != NULL && i != t->variantIdx) {
		continue;		/* v18b : S/v n'a que v */
	    }
	    for (j = 0; j < u->nfields && !found; j++) {
		const TclTypeField *g = &u->fields[j];

		if (u->variantOf != NULL && j != u->variantIdx) {
		    continue;
		}

		if (f->type == NULL) {
		    found = (g->type == NULL && g->literal != NULL
			    && f->literal != NULL && strcmp(Tcl_GetString(
			    g->literal), Tcl_GetString(f->literal)) == 0);
		} else {
		    found = (g->type != NULL && f->name != NULL
			    && g->name != NULL && strcmp(Tcl_GetString(g->name),
			    Tcl_GetString(f->name)) == 0
			    && TypeIncludes(g->type, f->type, depth + 1));
		}
	    }
	    if (!found) {
		return 0;
	    }
	}
	return 1;
    }
    if (t->kind == TCLT_SUM) {
	/* une somme se lit comme sa variante : chacune doit entrer */
	for (i = 0; i < t->nfields; i++) {
	    if (t->fields[i].type != NULL
		    ? !TypeIncludes(u, t->fields[i].type, depth + 1)
		    : TclTypeValidate(NULL, u, t->fields[i].literal, -1, NULL)
		    != TCL_OK) {
		return 0;
	    }
	}
	return 1;
    }
    if (u->kind == TCLT_SUM) {
	/* une union : une alternative l'inclut ; une somme : une seule
	 * variante peut prendre ses valeurs (sinon la déduction échoue) */
	int in = 0, other = 0;

	for (i = 0; i < u->nfields; i++) {
	    const TclType *vt = u->fields[i].type;

	    if (vt == NULL) {
		continue;
	    }
	    if (TypeIncludes(vt, t, depth + 1)) {
		in++;
	    } else if (MayOverlap(vt, t, 0)) {
		other++;
	    }
	}
	if (u->sumMode == TCLT_SUM_UNION) {
	    return in > 0;
	}
	return in == 1 && other == 0;
    }
    /* un prédicat, un nominal, un raffinement : leur base les inclut */
    if (u->pred != NULL) {
	return 0;			/* (U == T : vu plus haut) */
    }
    if (t->pred != NULL && t->predBase != NULL) {
	return TypeIncludes(u, t->predBase, depth + 1);
    }
    if (t->nominal && t->under != NULL && !t->refine) {
	return TypeIncludes(u, t->under, depth + 1);
    }
    if (u->nominal && !u->refine) {
	return 0;			/* deux nominaux sans lien */
    }
    switch (u->kind) {
    case TCLT_INT:
	return t->kind == TCLT_INT && TclTypeAssignable(u, t);
    case TCLT_DOUBLE:
	if (t->kind == TCLT_INT) {
	    /* exact jusqu'à 53 bits */
	    return (t->binKind == TCLBIN_SINT || t->binKind == TCLBIN_UINT)
		    && t->binSize > 0 && t->binSize * 8 <= 53;
	}
	return t->kind == TCLT_DOUBLE && TclTypeAssignable(u, t);
    case TCLT_LIST:
	if (t->kind != TCLT_LIST) {
	    return 0;
	}
	if (u->arity >= 0 && u->arity != t->arity) {
	    return 0;
	}
	return u->elem == NULL || TypeIncludes(u->elem, t->elem, depth + 1);
    case TCLT_DICT:
	return t->kind == TCLT_DICT
		&& TypeIncludes(u->key, t->key, depth + 1)
		&& TypeIncludes(u->elem, t->elem, depth + 1);
    case TCLT_PRODUCT:
	if (t->kind != TCLT_PRODUCT || t->nfields != u->nfields) {
	    return 0;
	}
	for (i = 0; i < u->nfields; i++) {
	    if ((u->fields[i].name == NULL) != (t->fields[i].name == NULL)
		    || (u->fields[i].name != NULL && strcmp(Tcl_GetString(
		    u->fields[i].name), Tcl_GetString(t->fields[i].name)) != 0)
		    || !TypeIncludes(u->fields[i].type, t->fields[i].type,
		    depth + 1)) {
		return 0;
	    }
	}
	return 1;
    case TCLT_VAR:
	return t->kind == TCLT_VAR && u->elem == t->elem
		&& u->varTyped == t->varTyped;
    default:
	return 0;
    }
}

/* v17z : un type, ou T.v (la variante v d'une somme T, comme le rend
 * type get) : la somme T. NULL et un message sinon. */
static TclType *
ParseTypeOrVariant(Tcl_Interp *interp, const char *tt, Tcl_Size tl)
{
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
    TclType *tp = (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;
    const char *dot = NULL, *q;

    if (tp != NULL) {
	Tcl_DiscardInterpState(st);
	return tp;
    }
    for (q = tt; q < tt + tl; q++) {
	if (*q == '/') {
	    dot = q;
	}
    }
    if (dot != NULL && dot > tt) {
	Tcl_InterpState st2 = Tcl_SaveInterpState(interp, TCL_OK);
	TclType *sp = TclTypeParse(interp, tt, dot - tt);

	Tcl_RestoreInterpState(interp, st2);
	if (sp != NULL && sp->kind == TCLT_SUM) {
	    Tcl_Obj *nm = Tcl_NewStringObj(dot + 1, tt + tl - dot - 1);
	    Tcl_Size k;

	    Tcl_IncrRefCount(nm);
	    k = TclTypeFieldIndex(sp, Tcl_GetString(nm));
	    Tcl_DecrRefCount(nm);
	    if (k >= 0) {
		Tcl_DiscardInterpState(st);
		return sp;
	    }
	}
    }
    Tcl_RestoreInterpState(interp, st);
    return (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;	/* le message */
}

/* v17z : le texte est-il un type ? (sans message) */
static int
TypeParsesQuietly(Tcl_Interp *interp, const char *tt, Tcl_Size tl)
{
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
    int ok = (TclTypeParse(interp, tt, tl) != NULL);

    Tcl_RestoreInterpState(interp, st);
    return ok;
}

/* v17z : l'indice du littéral NAME d'une somme, ou -1 */
static Tcl_Size
SumLiteralIndex(const TclType *tp, Tcl_Obj *name)
{
    Tcl_Size i;

    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type == NULL && tp->fields[i].literal != NULL
		&& strcmp(Tcl_GetString(tp->fields[i].literal),
		Tcl_GetString(name)) == 0) {
	    return i;
	}
    }
    return -1;
}

/* v17z : une règle type convert S.from S.to existe-t-elle ? */
static int
TclTypeHasVariantRule(Tcl_Interp *interp, TclType *sum, int from, int to)
{
    TypeData *d = GetData(interp);
    char key[512];

    if (sum->fields[from].name == NULL || sum->fields[to].name == NULL) {
	return 0;
    }
    snprintf(key, sizeof(key), "%s/%s\1%s/%s", sum->name,
	    Tcl_GetString(sum->fields[from].name), sum->name,
	    Tcl_GetString(sum->fields[to].name));
    return Tcl_FindHashEntry(&d->converts, key) != NULL;
}

int
TclTypeVariantConvert(Tcl_Interp *interp, TclType *sum, int from,
	Tcl_Obj *content, int to, Tcl_Obj **resPtr)
{
    TypeData *d = GetData(interp);
    TclTypeField *ff, *tf;
    Tcl_HashEntry *hPtr;
    Tcl_Obj *res = NULL;
    const char *fn, *tn;
    char key[512];

    if (sum == NULL || sum->kind != TCLT_SUM || from < 0 || to < 0
	    || from >= (int) sum->nfields || to >= (int) sum->nfields) {
	ERR(interp, "VARIANT", "no such variant");
	return TCL_ERROR;
    }
    ff = &sum->fields[from];
    tf = &sum->fields[to];
    fn = MemberName(sum, from);		/* v18b : un littéral aussi */
    tn = MemberName(sum, to);
    if (from == to) {
	*resPtr = Tcl_DuplicateObj(content);
	return TCL_OK;
    }
    snprintf(key, sizeof(key), "%s/%s\1%s/%s", sum->name, fn, sum->name, tn);
    hPtr = Tcl_FindHashEntry(&d->converts, key);
    if (hPtr != NULL) {
	res = ApplyConvert(interp, (Tcl_Obj *) Tcl_GetHashValue(hPtr),
		content);
	if (res == NULL) {
	    return TCL_ERROR;
	}
    } else if (VariantIncludes(ff, tf) && VariantIncludes(tf, ff)) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "the current variant of %s is \"%s\", not \"%s\"; both "
		    "have the same form, so reading one as the other needs a "
		    "rule: type convert %s/%s %s/%s {{x} ...}", sum->name, fn,
		    tn, sum->name, fn, sum->name, tn));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "VARIANT", (char *) NULL);
	}
	return TCL_ERROR;
    } else if (ff->type != NULL && tf->type != NULL) {
	Tcl_Obj *cur = TclNewAnnotated(interp, ff->type, -1, content), *out;

	Tcl_IncrRefCount(cur);
	if (TclTypeCast(interp, cur, tf->type, &out) != TCL_OK) {
	    Tcl_DecrRefCount(cur);
	    if (interp != NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"the current variant of %s is \"%s\", not \"%s\", and "
			"its value \"%s\" can't be read as %s", sum->name, fn,
			tn, Tcl_GetString(content), tf->type->name));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "VARIANT",
			(char *) NULL);
	    }
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(out);
	res = Tcl_DuplicateObj(TCL_ANNOT_CONTENT(out));
	Tcl_DecrRefCount(out);
	Tcl_DecrRefCount(cur);
    } else {
	ERR(interp, "VARIANT", "the current variant of %s is \"%s\", not "
		"\"%s\", and its value \"%s\" can't be read as that variant",
		sum->name, fn, tn, Tcl_GetString(content));
	return TCL_ERROR;
    }
    if ((TclSumTagged(sum) ? (tf->type != NULL && TclTypeValidate(interp,
	    tf->type, res, -1, NULL) != TCL_OK)
	    : TclTypeValidate(interp, sum, res, to, NULL) != TCL_OK)) {
	/* v16w : une somme balisée : res est la charge de la variante */
	TclDiscard(res);
	return TCL_ERROR;
    }
    *resPtr = res;
    return TCL_OK;
}


/* ====================================================================
 * type {c!}export T ?T ...? : en-tête C produit depuis les types
 * ====================================================================
 *
 * Un typedef par type nommé, dans l'ordre des dépendances ; produits en
 * struct, sommes de littéraux en enum, sommes en struct {int tag; union},
 * S($champ) en union seule, list(N).T en tableau, list($n).T final en
 * membre flexible ; string, list.T, dict et liens en Tcl_Obj *. Chaque
 * struct est suivi de _Static_assert sur sizeof et offsetof, calculés ici
 * avec les alignements de TclTypeAbiAlign : si le compilateur de
 * l'extension range autrement, la compilation échoue.
 */

typedef struct CGen {
    Tcl_Interp *interp;
    Tcl_DString defs;		/* les typedef, dans l'ordre */
    Tcl_HashTable done;		/* TclType * -> CGenNamed * */
    int needTcl;
    int depth;
    TclType *self;		/* typedef en cours d'un scalaire ou tableau
				 * nommé : sa propre déclaration, pas son nom */
} CGen;

typedef struct CGenNamed {
    char *cname;
    size_t size, align;
    int flex;			/* finit par un membre flexible */
    int busy;			/* en cours (récursion) */
} CGenNamed;

static size_t
CAlignUp(size_t x, size_t a)
{
    return (x + a - 1) / a * a;
}

/* Nom C : ASCII, accents usuels translittérés, le reste en "_". */
static void
CIdent(const char *s, Tcl_DString *ds)
{
    static const char *const kw[] = {
	"auto", "break", "case", "char", "const", "continue", "default", "do",
	"double", "else", "enum", "extern", "float", "for", "goto", "if",
	"inline", "int", "long", "register", "restrict", "return", "short",
	"signed", "sizeof", "static", "struct", "switch", "typedef", "union",
	"unsigned", "void", "volatile", "while", "bool", "true", "false", NULL
    };
    Tcl_Size start = Tcl_DStringLength(ds);
    const unsigned char *p = (const unsigned char *) s;
    int i;

    while (p[0] == ':' && p[1] == ':') {
	p += 2;			/* v16u : ::geom::point -> geom_point */
    }
    if (*p >= '0' && *p <= '9') {
	Tcl_DStringAppend(ds, "_", 1);
    }
    while (*p) {
	if (p[0] == ':' && p[1] == ':') {
	    Tcl_DStringAppend(ds, "_", 1);
	    p += 2;
	    continue;
	}
	if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')
		|| (*p >= '0' && *p <= '9') || *p == '_') {
	    Tcl_DStringAppend(ds, (const char *) p, 1);
	    p++;
	} else if (*p == 0xC3 && p[1] != 0) {
	    static const char map[] =	/* U+00C0 .. U+00FF */
		"AAAAAAACEEEEIIII_NOOOOO_OUUUUY__aaaaaaaceeeeiiii_nooooo_ouuuuy_y";
	    unsigned c = p[1];
	    char ch = (c >= 0x80 && c <= 0xBF) ? map[c - 0x80 + 0] : '_';

	    if (c >= 0x80 && c <= 0xBF) {
		ch = map[(c - 0x80) + 0];
	    }
	    Tcl_DStringAppend(ds, &ch, 1);
	    p += 2;
	} else {
	    Tcl_DStringAppend(ds, "_", 1);
	    p++;
	    while ((*p & 0xC0) == 0x80) {
		p++;			/* reste d'un caractère UTF-8 */
	    }
	}
    }
    for (i = 0; kw[i] != NULL; i++) {
	if (strcmp(Tcl_DStringValue(ds) + start, kw[i]) == 0) {
	    Tcl_DStringAppend(ds, "_", 1);
	    break;
	}
    }
}

/* Un type à nommer (typedef) : défini par type def, sans paramètres. */
static int
CIsNamed(const TclType *tp)
{
    return tp->nominal && !tp->reserved && strchr(tp->name, '(') == NULL
	    && strchr(tp->name, '<') == NULL && tp->binTag == NULL;
}

static int CDecl(CGen *g, TclType *tp, const char *name, int last,
	Tcl_DString *out, size_t *sizePtr, size_t *alignPtr, int *flexPtr,
	const char *where);
static CGenNamed *CEmitNamed(CGen *g, TclType *tp);

static int
CErr(CGen *g, const char *where, const char *msg, const char *tname)
{
    Tcl_SetObjResult(g->interp, Tcl_ObjPrintf("type {c!}export: %s%s%s%s", where,
	    *where ? ": " : "", msg, tname ? tname : ""));
    Tcl_SetErrorCode(g->interp, "TCL", "TYPE", "C", (char *) NULL);
    return TCL_ERROR;
}

/* Scalaire : texte du type C, taille, alignement ; 0 si ce n'en est pas un,
 * -1 après une erreur. */
static int
CScalar(CGen *g, const TclType *tp, Tcl_DString *base, size_t *sz,
	size_t *al, const char *where)
{
    union { uint16_t u; unsigned char c[2]; } bo;
    int native;

    bo.u = 1;
    native = bo.c[0] ? TCLBIN_LE : TCLBIN_BE;
    if (tp->kind != TCLT_INT && tp->kind != TCLT_DOUBLE) {
	return 0;
    }
    if (tp->binEnd != TCLBIN_AUTO && tp->binEnd != native) {
	CErr(g, where, "the byte order differs from this machine's: ",
		tp->name);
	return -1;
    }
    if (tp->bitWidth != 0) {
	CErr(g, where, "a bitarray has no C struct form: ", tp->name);
	return -1;
    }
    if (tp->kind == TCLT_DOUBLE) {
	int b = (tp->binKind == TCLBIN_FLOAT) ? (int) tp->binSize * 8 : 64;

	Tcl_DStringAppend(base, b == 32 ? "float" : "double", -1);
	*sz = (size_t) b / 8;
	*al = (size_t) TclTypeAbiAlign(1, b);
	return 1;
    }
    if ((tp->binKind == TCLBIN_SINT || tp->binKind == TCLBIN_UINT)
	    && (tp->binSize == 1 || tp->binSize == 2 || tp->binSize == 4
		|| tp->binSize == 8)) {
	char buf[16];

	snprintf(buf, sizeof(buf), "%sint%d_t",
		tp->binKind == TCLBIN_UINT ? "u" : "", (int) tp->binSize * 8);
	Tcl_DStringAppend(base, buf, -1);
	*sz = (size_t) tp->binSize;
	*al = (size_t) TclTypeAbiAlign(0, (int) tp->binSize * 8);
	return 1;
    }
    CErr(g, where, "int has no fixed size in C: use int(s,n) or int(u,n) "
	    "with n = 8, 16, 32 or 64, not ", tp->name);
    return -1;
}

/* Corps d'un struct pour un produit ; rend taille, alignement, flex. */
static int
CStructBody(CGen *g, TclType *tp, Tcl_DString *out, size_t *sz, size_t *al,
	int *flex, Tcl_DString *asserts, const char *cname, const char *prefix)
{
    size_t off = 0, align = 1;
    Tcl_Size i;
    int fl = 0;

    Tcl_DStringAppend(out, "struct {\n", -1);
    for (i = 0; i < tp->nfields; i++) {
	Tcl_DString fn, decl, where;
	size_t fs, fa;
	int ff = 0;

	Tcl_DStringInit(&fn);
	Tcl_DStringInit(&decl);
	Tcl_DStringInit(&where);
	CIdent(Tcl_GetString(tp->fields[i].name), &fn);
	Tcl_DStringAppend(&where, tp->name, -1);
	Tcl_DStringAppend(&where, ".", 1);
	Tcl_DStringAppend(&where, Tcl_GetString(tp->fields[i].name), -1);
	if (CDecl(g, tp->fields[i].type, Tcl_DStringValue(&fn),
		i == tp->nfields - 1, &decl, &fs, &fa, &ff,
		Tcl_DStringValue(&where)) != TCL_OK) {
	    Tcl_DStringFree(&fn);
	    Tcl_DStringFree(&decl);
	    Tcl_DStringFree(&where);
	    return TCL_ERROR;
	}
	off = CAlignUp(off, fa);
	if (fa > align) {
	    align = fa;
	}
	Tcl_DStringAppend(out, "    ", 4);
	Tcl_DStringAppend(out, Tcl_DStringValue(&decl), -1);
	Tcl_DStringAppend(out, ";\n", 2);
	if (asserts != NULL) {
	    char buf[64];

	    snprintf(buf, sizeof(buf), "%llu", (unsigned long long) off);
	    Tcl_DStringAppend(asserts, "_Static_assert(offsetof(", -1);
	    Tcl_DStringAppend(asserts, cname, -1);
	    Tcl_DStringAppend(asserts, ", ", 2);
	    Tcl_DStringAppend(asserts, prefix, -1);
	    Tcl_DStringAppend(asserts, Tcl_DStringValue(&fn), -1);
	    Tcl_DStringAppend(asserts, ") == ", -1);
	    Tcl_DStringAppend(asserts, buf, -1);
	    Tcl_DStringAppend(asserts, ", \"", 3);
	    Tcl_DStringAppend(asserts, Tcl_DStringValue(&where), -1);
	    Tcl_DStringAppend(asserts, ": offset\");\n", -1);
	}
	off += fs;
	fl = ff;
	Tcl_DStringFree(&fn);
	Tcl_DStringFree(&decl);
	Tcl_DStringFree(&where);
    }
    Tcl_DStringAppend(out, "}", 1);
    *sz = CAlignUp(off, align);
    *al = align;
    *flex = fl;
    return TCL_OK;
}

/* Une somme : enum (littéraux seuls), union (S($champ)), ou struct
 * {int tag; union}. Les noms de variantes en énumérateurs NOM_variante. */
static int
CSumBody(CGen *g, TclType *tp, const char *cname, Tcl_DString *out,
	size_t *sz, size_t *al, const char *where)
{
    Tcl_Size i;
    int lits = 1, unionOnly = (tp->binTag != NULL);
    size_t us = 0, ua = 1;
    Tcl_DString un;

    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type != NULL) {
	    lits = 0;
	}
    }
    if (lits) {
	Tcl_DStringAppend(out, "enum {", -1);
	for (i = 0; i < tp->nfields; i++) {
	    Tcl_DStringAppend(out, i ? ", " : " ", -1);
	    CIdent(cname, out);
	    Tcl_DStringAppend(out, "_", 1);
	    CIdent(Tcl_GetString(tp->fields[i].literal), out);
	}
	Tcl_DStringAppend(out, " }", -1);
	*sz = sizeof(int);
	*al = (size_t) TclTypeAbiAlign(0, 32);
	return TCL_OK;
    }
    Tcl_DStringInit(&un);
    Tcl_DStringAppend(&un, "union {\n", -1);
    for (i = 0; i < tp->nfields; i++) {
	Tcl_DString fn, decl;
	size_t fs, fa;
	int ff = 0;
	char vbuf[32];

	if (tp->fields[i].type == NULL) {
	    continue;			/* variante littérale : la balise seule */
	}
	Tcl_DStringInit(&fn);
	Tcl_DStringInit(&decl);
	if (tp->fields[i].name != NULL) {
	    CIdent(Tcl_GetString(tp->fields[i].name), &fn);
	} else {
	    snprintf(vbuf, sizeof(vbuf), "v%d", (int) i + 1);
	    Tcl_DStringAppend(&fn, vbuf, -1);
	}
	if (CDecl(g, tp->fields[i].type, Tcl_DStringValue(&fn), 0, &decl,
		&fs, &fa, &ff, where) != TCL_OK) {
	    Tcl_DStringFree(&fn);
	    Tcl_DStringFree(&decl);
	    Tcl_DStringFree(&un);
	    return TCL_ERROR;
	}
	Tcl_DStringAppend(&un, "        ", -1);
	Tcl_DStringAppend(&un, Tcl_DStringValue(&decl), -1);
	Tcl_DStringAppend(&un, ";\n", 2);
	if (fs > us) {
	    us = fs;
	}
	if (fa > ua) {
	    ua = fa;
	}
	Tcl_DStringFree(&fn);
	Tcl_DStringFree(&decl);
    }
    Tcl_DStringAppend(&un, "    }", -1);
    us = CAlignUp(us, ua);
    if (unionOnly) {
	/* S($champ) : la variante est donnée par le champ frère */
	Tcl_DStringAppend(out, Tcl_DStringValue(&un), -1);
	*sz = us;
	*al = ua;
    } else {
	size_t ta = (size_t) TclTypeAbiAlign(0, 32);
	size_t uoff = CAlignUp(sizeof(int), ua);

	Tcl_DStringAppend(out, "struct {\n    int tag;    /* ", -1);
	for (i = 0; i < tp->nfields; i++) {
	    Tcl_DStringAppend(out, i ? ", " : "", -1);
	    CIdent(cname, out);
	    Tcl_DStringAppend(out, "_", 1);
	    if (tp->fields[i].name != NULL) {
		CIdent(Tcl_GetString(tp->fields[i].name), out);
	    } else if (tp->fields[i].literal != NULL) {
		CIdent(Tcl_GetString(tp->fields[i].literal), out);
	    } else {
		char vbuf[32];

		snprintf(vbuf, sizeof(vbuf), "v%d", (int) i + 1);
		Tcl_DStringAppend(out, vbuf, -1);
	    }
	}
	Tcl_DStringAppend(out, " */\n    ", -1);
	Tcl_DStringAppend(out, Tcl_DStringValue(&un), -1);
	Tcl_DStringAppend(out, " u;\n}", -1);
	*al = ua > ta ? ua : ta;
	*sz = CAlignUp(uoff + us, *al);
    }
    Tcl_DStringFree(&un);
    return TCL_OK;
}

/* Déclaration "TYPE nom[...]" d'un champ (ou d'une variante). */
static int
CDecl(CGen *g, TclType *tp, const char *name, int last, Tcl_DString *out,
	size_t *sz, size_t *al, int *flex, const char *where)
{
    int r, isSelf = (tp == g->self);

    g->self = NULL;
    *flex = 0;
    if (++g->depth > 64) {
	g->depth--;
	return CErr(g, where, "type nested too deeply", NULL);
    }
    if (tp->kind == TCLT_LIST && tp->binDyn == NULL && tp->arity < 0
	    && CIsNamed(tp) && !isSelf) {
	goto pointer;			/* list.T nommé : Tcl_Obj * */
    }
    if (!isSelf && CIsNamed(tp) && tp->kind != TCLT_STRING && tp->kind != TCLT_VAR
	    && tp->kind != TCLT_DICT) {
	CGenNamed *nm = CEmitNamed(g, tp);

	if (nm == NULL) {
	    g->depth--;
	    return TCL_ERROR;
	}
	if (nm->busy) {
	    g->depth--;
	    return CErr(g, where, "a recursive type needs a pointer, which "
		    "the C export does not make yet: ", tp->name);
	}
	Tcl_DStringAppend(out, nm->cname, -1);
	Tcl_DStringAppend(out, " ", 1);
	Tcl_DStringAppend(out, name, -1);
	*sz = nm->size;
	*al = nm->align;
	*flex = nm->flex;
	g->depth--;
	return TCL_OK;
    }
    {
	Tcl_DString base;

	Tcl_DStringInit(&base);
	r = CScalar(g, tp, &base, sz, al, where);
	if (r != 0) {
	    if (r > 0) {
		Tcl_DStringAppend(out, Tcl_DStringValue(&base), -1);
		Tcl_DStringAppend(out, " ", 1);
		Tcl_DStringAppend(out, name, -1);
	    }
	    Tcl_DStringFree(&base);
	    g->depth--;
	    return r > 0 ? TCL_OK : TCL_ERROR;
	}
	Tcl_DStringFree(&base);
    }
    switch (tp->kind) {
    case TCLT_STRING:
	if ((tp->binKind == TCLBIN_STR || tp->binKind == TCLBIN_BYTES)
		&& tp->binDyn == NULL && tp->binSize > 0) {
	    char buf[48];

	    snprintf(buf, sizeof(buf), "[%lld]", (long long) tp->binSize);
	    Tcl_DStringAppend(out, tp->binKind == TCLBIN_BYTES ? "uint8_t "
		    : "char ", -1);
	    Tcl_DStringAppend(out, name, -1);
	    Tcl_DStringAppend(out, buf, -1);
	    *sz = (size_t) tp->binSize;
	    *al = 1;
	    g->depth--;
	    return TCL_OK;
	}
	goto pointer;
    case TCLT_DICT:
    case TCLT_VAR:
	goto pointer;
    case TCLT_LIST: {
	Tcl_DString inner, suffix;
	size_t es, ea;
	int ef;

	if (tp->arity < 0 && tp->binDyn == NULL) {
	    goto pointer;
	}
	if (tp->binDyn != NULL && !last) {
	    g->depth--;
	    return CErr(g, where, "a list whose length depends on another "
		    "field is a flexible array member, so it must be the last "
		    "field", NULL);
	}
	Tcl_DStringInit(&suffix);
	if (tp->binDyn != NULL) {
	    Tcl_DStringAppend(&suffix, "[]", 2);
	} else {
	    char buf[32];

	    snprintf(buf, sizeof(buf), "[%lld]", (long long) tp->arity);
	    Tcl_DStringAppend(&suffix, buf, -1);
	}
	Tcl_DStringInit(&inner);
	Tcl_DStringAppend(&inner, name, -1);
	Tcl_DStringAppend(&inner, Tcl_DStringValue(&suffix), -1);
	if (CDecl(g, tp->elem, Tcl_DStringValue(&inner), 0, out, &es, &ea,
		&ef, where) != TCL_OK) {
	    Tcl_DStringFree(&inner);
	    Tcl_DStringFree(&suffix);
	    g->depth--;
	    return TCL_ERROR;
	}
	Tcl_DStringFree(&inner);
	Tcl_DStringFree(&suffix);
	if (ef) {
	    g->depth--;
	    return CErr(g, where, "an array of structs ending in a flexible "
		    "member is not valid C", NULL);
	}
	*sz = (tp->binDyn != NULL) ? 0 : es * (size_t) tp->arity;
	*al = ea;
	*flex = (tp->binDyn != NULL);
	g->depth--;
	return TCL_OK;
    }
    case TCLT_PRODUCT: {
	int ff;

	if (CStructBody(g, tp, out, sz, al, &ff, NULL, NULL, NULL) != TCL_OK) {
	    g->depth--;
	    return TCL_ERROR;
	}
	Tcl_DStringAppend(out, " ", 1);
	Tcl_DStringAppend(out, name, -1);
	*flex = ff;
	g->depth--;
	return TCL_OK;
    }
    case TCLT_SUM: {
	Tcl_DString cn;

	Tcl_DStringInit(&cn);
	CIdent(name, &cn);
	if (CSumBody(g, tp, Tcl_DStringValue(&cn), out, sz, al, where)
		!= TCL_OK) {
	    Tcl_DStringFree(&cn);
	    g->depth--;
	    return TCL_ERROR;
	}
	Tcl_DStringFree(&cn);
	Tcl_DStringAppend(out, " ", 1);
	Tcl_DStringAppend(out, name, -1);
	g->depth--;
	return TCL_OK;
    }
    default:
	break;
    }
  pointer:
    g->needTcl = 1;
    Tcl_DStringAppend(out, "Tcl_Obj *", -1);
    Tcl_DStringAppend(out, name, -1);
    Tcl_DStringAppend(out, "    /* ", -1);
    Tcl_DStringAppend(out, tp->name, -1);
    Tcl_DStringAppend(out, " */", -1);
    *sz = sizeof(void *);
    *al = (size_t) TclTypeAbiAlign(0, 0);
    g->depth--;
    return TCL_OK;
}

/* Valeurs par défaut en initialiseur C : seulement si chaque champ en a
 * une qui s'écrit en C (un nombre), produits imbriqués compris. */
static int
CInit(TclType *tp, Tcl_DString *out)
{
    Tcl_Size i;

    if (tp->kind != TCLT_PRODUCT) {
	return 0;
    }
    Tcl_DStringAppend(out, "{", 1);
    for (i = 0; i < tp->nfields; i++) {
	TclType *ft = tp->fields[i].type;
	double dv;

	Tcl_DStringAppend(out, i ? ", " : " ", -1);
	if (ft->kind == TCLT_PRODUCT && tp->fields[i].defval == NULL) {
	    if (!CInit(ft, out)) {
		return 0;
	    }
	    continue;
	}
	if (tp->fields[i].defval == NULL
		|| (ft->kind != TCLT_INT && ft->kind != TCLT_DOUBLE)
		|| Tcl_GetDoubleFromObj(NULL, tp->fields[i].defval, &dv)
			!= TCL_OK) {
	    return 0;
	}
	Tcl_DStringAppend(out, Tcl_GetString(tp->fields[i].defval), -1);
    }
    Tcl_DStringAppend(out, " }", 2);
    return 1;
}

static CGenNamed *
CEmitNamed(CGen *g, TclType *tp)
{
    Tcl_HashEntry *h;
    CGenNamed *nm;
    Tcl_DString cn, body, asserts;
    int isNew, flex = 0;
    size_t sz = 0, al = 1;

    h = Tcl_CreateHashEntry(&g->done, (char *) tp, &isNew);
    if (!isNew) {
	return (CGenNamed *) Tcl_GetHashValue(h);
    }
    nm = (CGenNamed *) Tcl_Alloc(sizeof(CGenNamed));
    memset(nm, 0, sizeof(*nm));
    Tcl_SetHashValue(h, nm);
    Tcl_DStringInit(&cn);
    {
	/*
	 * v16u : le nom C d'un type d'un espace de noms est son dernier mot
	 * (::math::geometry::point -> point), comme namespace tail ; si un
	 * autre type déjà exporté a le même, le nom qualifié
	 * (math_geometry_point).
	 */
	const char *tail = tp->name, *q;
	Tcl_HashSearch hs;
	Tcl_HashEntry *e;

	for (q = tp->name; q[0] != '\0'; q++) {
	    if (q[0] == ':' && q[1] == ':') {
		tail = q + 2;
	    }
	}
	CIdent(tail, &cn);
	for (e = Tcl_FirstHashEntry(&g->done, &hs); tail != tp->name
		&& e != NULL; e = Tcl_NextHashEntry(&hs)) {
	    CGenNamed *o = (CGenNamed *) Tcl_GetHashValue(e);

	    if (o != nm && o->cname != NULL
		    && strcmp(o->cname, Tcl_DStringValue(&cn)) == 0) {
		Tcl_DStringSetLength(&cn, 0);
		CIdent(tp->name, &cn);
		break;
	    }
	}
    }
    nm->cname = (char *) Tcl_Alloc(Tcl_DStringLength(&cn) + 1);
    strcpy(nm->cname, Tcl_DStringValue(&cn));
    nm->busy = 1;
    Tcl_DStringInit(&body);
    Tcl_DStringInit(&asserts);
    if (tp->kind == TCLT_PRODUCT) {
	if (CStructBody(g, tp, &body, &sz, &al, &flex, &asserts, nm->cname, "")
		!= TCL_OK) {
	    goto fail;
	}
    } else if (tp->kind == TCLT_SUM) {
	if (CSumBody(g, tp, nm->cname, &body, &sz, &al, tp->name) != TCL_OK) {
	    goto fail;
	}
    } else {
	/* scalaire, tableau : typedef de la déclaration */
	g->self = (tp->under != NULL && tp->kind != TCLT_LIST) ? tp->under : tp;
	if (CDecl(g, tp->under != NULL && tp->kind != TCLT_LIST ? tp->under : tp,
		nm->cname, 1, &body, &sz, &al, &flex, tp->name) != TCL_OK) {
	    goto fail;
	}
	if (flex) {
	    CErr(g, tp->name, "a flexible array needs an enclosing struct",
		    NULL);
	    goto fail;
	}
    }
    Tcl_DStringAppend(&g->defs, "/* ", 3);
    Tcl_DStringAppend(&g->defs, tp->name, -1);
    Tcl_DStringAppend(&g->defs, " */\ntypedef ", -1);
    Tcl_DStringAppend(&g->defs, Tcl_DStringValue(&body), -1);
    if (tp->kind == TCLT_PRODUCT || tp->kind == TCLT_SUM) {
	Tcl_DStringAppend(&g->defs, " ", 1);
	Tcl_DStringAppend(&g->defs, nm->cname, -1);
    }
    Tcl_DStringAppend(&g->defs, ";\n", 2);
    {
	char buf[200];

	if (!flex) {
	    snprintf(buf, sizeof(buf), "_Static_assert(sizeof(%s) == %llu, "
		    "\"%s: size\");\n", nm->cname, (unsigned long long) sz,
		    nm->cname);
	} else {
	    snprintf(buf, sizeof(buf), "_Static_assert(sizeof(%s) >= %llu, "
		    "\"%s: size\");\n", nm->cname, (unsigned long long) sz,
		    nm->cname);
	}
	Tcl_DStringAppend(&g->defs, buf, -1);
    }
    Tcl_DStringAppend(&g->defs, Tcl_DStringValue(&asserts), -1);
    if (tp->kind == TCLT_PRODUCT) {
	Tcl_DString init;

	Tcl_DStringInit(&init);
	if (CInit(tp, &init)) {
	    Tcl_DStringAppend(&g->defs, "#define ", -1);
	    {
		const char *c;

		for (c = nm->cname; *c; c++) {
		    char u = (char) ((*c >= 'a' && *c <= 'z') ? *c - 32 : *c);

		    Tcl_DStringAppend(&g->defs, &u, 1);
		}
	    }
	    Tcl_DStringAppend(&g->defs, "_INIT ", -1);
	    Tcl_DStringAppend(&g->defs, Tcl_DStringValue(&init), -1);
	    Tcl_DStringAppend(&g->defs, "\n", 1);
	}
	Tcl_DStringFree(&init);
    }
    Tcl_DStringAppend(&g->defs, "\n", 1);
    nm->size = sz;
    nm->align = al;
    nm->flex = flex;
    nm->busy = 0;
    Tcl_DStringFree(&cn);
    Tcl_DStringFree(&body);
    Tcl_DStringFree(&asserts);
    return nm;

  fail:
    Tcl_DStringFree(&cn);
    Tcl_DStringFree(&body);
    Tcl_DStringFree(&asserts);
    return NULL;
}

static int
TypeCCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    CGen g;
    Tcl_Size i;
    Tcl_HashSearch hs;
    Tcl_HashEntry *h;
    int rc = TCL_OK;
    Tcl_DString head;
    char buf[200];
    union { uint16_t u; unsigned char c[2]; } bo;

    if (objc < 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "type ?type ...?");
	return TCL_ERROR;
    }
    memset(&g, 0, sizeof(g));
    g.interp = interp;
    Tcl_DStringInit(&g.defs);
    Tcl_InitHashTable(&g.done, TCL_ONE_WORD_KEYS);
    for (i = 2; i < objc && rc == TCL_OK; i++) {
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(objv[i], &tl);
	TclType *tp = TclTypeParse(interp, tt, tl);

	if (tp == NULL) {
	    rc = TCL_ERROR;
	} else if (!CIsNamed(tp)) {
	    rc = CErr(&g, "", "give names defined by type def, not ", tp->name);
	} else if (CEmitNamed(&g, tp) == NULL) {
	    rc = TCL_ERROR;
	}
    }
    if (rc == TCL_OK) {
	bo.u = 1;
	Tcl_DStringInit(&head);
	snprintf(buf, sizeof(buf), "/* Produit par type {c!}export : %s-endian, "
		"pointeurs de %d octets. Ne pas modifier : regénérer. */\n",
		bo.c[0] ? "little" : "big", (int) sizeof(void *));
	Tcl_DStringAppend(&head, buf, -1);
	Tcl_DStringAppend(&head, "#include <stdint.h>\n#include <stddef.h>\n",
		-1);
	/* les contrôles de taille sont des _Static_assert (C11) : un
	 * compilateur C99 sans en-tête qui le fournisse (tcc 0.9.27 sous
	 * Windows) reçoit l'équivalent, un tableau de taille négative */
	Tcl_DStringAppend(&head, "#if !defined(__cplusplus) && "
		"!defined(_Static_assert) \\\n"
		"\t&& (!defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L)\n"
		"#define TCLT_SA_CAT_(a, b) a##b\n"
		"#define TCLT_SA_CAT(a, b) TCLT_SA_CAT_(a, b)\n"
		"#define _Static_assert(c, m) typedef char "
		"TCLT_SA_CAT(tclt_static_assert_, __LINE__)[(c) ? 1 : -1]\n"
		"#endif\n", -1);
	if (g.needTcl) {
	    Tcl_DStringAppend(&head, "#include <tcl.h>\n", -1);
	}
	Tcl_DStringAppend(&head, "\n", 1);
	Tcl_DStringAppend(&head, Tcl_DStringValue(&g.defs), -1);
	Tcl_DStringResult(interp, &head);
    }
    for (h = Tcl_FirstHashEntry(&g.done, &hs); h; h = Tcl_NextHashEntry(&hs)) {
	CGenNamed *nm = (CGenNamed *) Tcl_GetHashValue(h);

	Tcl_Free(nm->cname);
	Tcl_Free(nm);
    }
    Tcl_DeleteHashTable(&g.done);
    Tcl_DStringFree(&g.defs);
    return rc;
}

/* --------------------------------------------------------------------
 * type deref : le type d'une valeur dont les liens ont été suivis
 * -------------------------------------------------------------------- */

static int
HasLinkG(const TclType *tp, const TclType **stack, int depth)
{
    Tcl_Size i;

    if (tp == NULL) {
	return 0;
    }
    if (tp->kind == TCLT_VAR) {
	return 1;
    }
    for (i = 0; i < depth; i++) {
	if (stack[i] == tp) {
	    return 0;			/* type récursif : déjà en cours */
	}
    }
    if (depth >= 63) {
	return 0;
    }
    stack[depth] = tp;
    switch (tp->kind) {
    case TCLT_LIST:
    case TCLT_DICT:
	return HasLinkG(tp->elem, stack, depth + 1);
    case TCLT_PRODUCT:
    case TCLT_SUM:
	for (i = 0; i < tp->nfields; i++) {
	    if (HasLinkG(tp->fields[i].type, stack, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    default:
	return 0;
    }
}

int
TclTypeHasLink(const TclType *tp)
{
    const TclType *stack[64];

    return HasLinkG(tp, stack, 0);
}

static TclType *
DerefTypeG(Tcl_Interp *interp, TypeData *d, TclType *tp, const TclType **stack,
	int depth)
{
    Tcl_Size i;
    TclType *e;

    if (!TclTypeHasLink(tp)) {
	return tp;
    }
    if (tp->kind == TCLT_VAR) {
	return tp->elem;		/* var.T donne T (var seul : string) */
    }
    /* Produits et sommes récursifs : le descripteur en cours est retrouvé
     * dans d->derefs. Une collection récursive sans produit ni somme n'a
     * pas de sens ici. */
    if (tp->kind == TCLT_LIST || tp->kind == TCLT_DICT) {
	for (i = 0; i < depth; i++) {
	    if (stack[i] == tp) {
		ERR(interp, "DEREF", "type deref: the recursive type %s "
			"contains links", tp->name);
		return NULL;
	    }
	}
    }
    stack[depth] = tp;
    switch (tp->kind) {
    case TCLT_LIST:
	e = DerefTypeG(interp, d, tp->elem, stack, depth + 1);
	if (e == NULL) {
	    return NULL;
	}
	return (tp->arity >= 0) ? TclTypesMakeListN(d, e, tp->arity)
		: tp->lenRange ? TclTypesMakeListRange(d, e, tp->lenMin,
		    tp->lenMax) : TclTypesMakeList(d, e);
    case TCLT_DICT: {
	TclDictKey *keys = NULL;

	e = DerefTypeG(interp, d, tp->elem, stack, depth + 1);
	if (e == NULL) {
	    return NULL;
	}
	if (tp->keyed) {
	    keys = (TclDictKey *) Tcl_Alloc(tp->nkeys * sizeof(TclDictKey));
	    for (i = 0; i < tp->nkeys; i++) {
		keys[i] = tp->keys[i];
		Tcl_IncrRefCount(keys[i].name);
		if (keys[i].defval != NULL) {
		    Tcl_IncrRefCount(keys[i].defval);
		}
		if (keys[i].defcmd != NULL) {
		    Tcl_IncrRefCount(keys[i].defcmd);
		}
	    }
	}
	return TclTypesMakeDict(d, e, tp->keyed, keys, tp->nkeys);
    }
    case TCLT_PRODUCT:
    case TCLT_SUM: {
	/*
	 * Le type est enregistré AVANT son contenu : un type récursif
	 * (tree(var) contient list.tree(var)) retombe alors sur ce même
	 * descripteur au lieu de boucler.
	 */

	Tcl_HashEntry *hPtr;
	TclType *nt;
	TclTypeField *f;
	char name[300];
	int isNew;

	hPtr = Tcl_CreateHashEntry(&d->derefs, (const char *) tp, &isNew);
	if (!isNew) {
	    return (TclType *) Tcl_GetHashValue(hPtr);
	}
	snprintf(name, sizeof(name), "deref(%.280s)", tp->name);
	nt = NewType(d, tp->kind, name);
	Tcl_SetHashValue(hPtr, nt);
	f = (TclTypeField *) Tcl_Alloc(tp->nfields * sizeof(TclTypeField));
	memset(f, 0, tp->nfields * sizeof(TclTypeField));
	for (i = 0; i < tp->nfields; i++) {
	    f[i] = tp->fields[i];
	    if (f[i].type != NULL) {
		f[i].type = DerefTypeG(interp, d, f[i].type, stack, depth + 1);
		if (f[i].type == NULL) {
		    Tcl_DeleteHashEntry(hPtr);
		    Tcl_Free(f);
		    return NULL;
		}
	    }
	}
	for (i = 0; i < tp->nfields; i++) {
	    if (f[i].name != NULL) {
		Tcl_IncrRefCount(f[i].name);
	    }
	    if (f[i].literal != NULL) {
		Tcl_IncrRefCount(f[i].literal);
	    }
	    if (f[i].defval != NULL) {
		Tcl_IncrRefCount(f[i].defval);
	    }
	    if (f[i].defcmd != NULL) {
		Tcl_IncrRefCount(f[i].defcmd);
	    }
	}
	if (tp->kind == TCLT_SUM) {
	    SortVariants(f, tp->nfields);
	}
	nt->fields = f;
	nt->nfields = tp->nfields;
	return nt;
    }
    default:
	return tp;
    }
}

TclType *
TclTypeDerefType(Tcl_Interp *interp, TclType *tp)
{
    const TclType *stack[64];

    return DerefTypeG(interp, GetData(interp), tp, stack, 0);
}

static int
TypeDerefCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Tcl_Obj *res = NULL;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "value");
	return TCL_ERROR;
    }
    if (TclValueDeref(interp, objv[2], &res) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);
    Tcl_DecrRefCount(res);
    return TCL_OK;
}

/* --------------------------------------------------------------------
 * La commande "type" : def, alias, convert
 * -------------------------------------------------------------------- */

static void
CopyInto(TclType *into, const TclType *res)
{
    Tcl_Size i;

    into->kind = res->kind;
    into->key = res->key;
    into->elem = res->elem;
    into->arity = res->arity;
    into->keyed = res->keyed;
    into->varTyped = res->varTyped;
    into->bitWidth = res->bitWidth;
    into->bitMsb0 = res->bitMsb0;
    into->binKind = res->binKind;
    into->binSize = res->binSize;
    into->binEnd = res->binEnd;
    into->binEnc = res->binEnc;
    into->binDyn = res->binDyn;
    into->binAt = res->binAt;
    into->binAtBody = res->binAtBody;
    into->binLink = res->binLink;
    into->binTag = res->binTag;
    into->sumMode = res->sumMode;
    into->variantOf = res->variantOf;	/* v18b : type def chaud temp/celsius */
    into->variantIdx = res->variantIdx;
    if (res->pred != NULL && into->pred == NULL) {
	/* v17u : type def pair int(($%2==0)) : le prédicat suit */
	into->pred = res->pred;
	Tcl_IncrRefCount(into->pred);
	into->predBase = res->predBase;
	into->predInterp = res->predInterp;
    }
    if (into->family == NULL && res->family != NULL) {
	/* type def mm {grandeur(L, 0.001)} : mm hérite de la famille et des
	 * paramètres de l'instance (règles de famille de type convert). */
	into->family = res->family;
	into->familyArgs = res->familyArgs;
	Tcl_IncrRefCount(into->familyArgs);
    }
    if (res->nkeys > 0) {
	into->keys = (TclDictKey *) Tcl_Alloc(res->nkeys * sizeof(TclDictKey));
	into->nkeys = res->nkeys;
	for (i = 0; i < res->nkeys; i++) {
	    into->keys[i] = res->keys[i];
	    Tcl_IncrRefCount(into->keys[i].name);
	    if (into->keys[i].defval != NULL) {
		Tcl_IncrRefCount(into->keys[i].defval);
	    }
	    if (into->keys[i].defcmd != NULL) {
		Tcl_IncrRefCount(into->keys[i].defcmd);
	    }
	}
    }
    if (res->kind == TCLT_INT || res->kind == TCLT_DOUBLE
	    || res->kind == TCLT_STRING) {
	into->under = (TclType *) res;
    }
    if (res->nfields > 0) {
	into->fields = (TclTypeField *) Tcl_Alloc(
		res->nfields * sizeof(TclTypeField));
	into->nfields = res->nfields;
	for (i = 0; i < res->nfields; i++) {
	    into->fields[i] = res->fields[i];
	    if (into->fields[i].name != NULL) {
		Tcl_IncrRefCount(into->fields[i].name);
	    }
	    if (into->fields[i].literal != NULL) {
		Tcl_IncrRefCount(into->fields[i].literal);
	    }
	    if (into->fields[i].defval != NULL) {
		Tcl_IncrRefCount(into->fields[i].defval);
	    }
	    if (into->fields[i].defcmd != NULL) {
		Tcl_IncrRefCount(into->fields[i].defcmd);
	    }
	}
    }
}

/* L'argument de définition : annotation du parseur ({double}x) ou mot
 * ordinaire. Dans le premier cas on reconstruit le texte {type}suffixe,
 * que l'analyseur de types lit comme un groupe nommé : {double}x est donc
 * un produit à un champ. Pour une liste de point, on écrit list.point. */
static const char *
DefinitionText(Tcl_Interp *interp, Tcl_Obj *obj, Tcl_DString *ds)
{
    Tcl_Obj *content, *raw;
    int kind = TclAnnotInfo(obj, &content, NULL, NULL, &raw);

    (void) interp;
    Tcl_DStringInit(ds);
    if (kind == 2) {
	Tcl_DStringAppend(ds, "{", 1);
	Tcl_DStringAppend(ds, Tcl_GetString(raw), TCL_AUTO_LENGTH);
	Tcl_DStringAppend(ds, "}", 1);
	Tcl_DStringAppend(ds, Tcl_GetString(content), TCL_AUTO_LENGTH);
    } else {
	Tcl_DStringAppend(ds, Tcl_GetString(obj), TCL_AUTO_LENGTH);
    }
    return Tcl_DStringValue(ds);
}

static int
CheckNewName(Tcl_Interp *interp, TypeData *d, const char *full)
{
    const char *q, *name = full;

    /* v16u : NAME est déjà qualifié (::geom::point) ; seul le dernier mot
     * est un nom de type (l'espace de noms est celui de Tcl). */
    for (q = full; q[0] != '\0'; q++) {
	if (q[0] == ':' && q[1] == ':') {
	    name = q + 2;
	}
    }
    if (name[0] == '\0') {
	ERR(interp, "NAME", "empty type name");
	return TCL_ERROR;
    }
    /* Un nom de type est un mot nu : lettres, chiffres, "_" (le même
     * jeu de caractères que l'analyseur), sans chiffre initial. Les noms
     * canoniques anonymes (list<int>, prod<...>) ne peuvent donc jamais
     * entrer en collision avec un nom défini par l'utilisateur. */
    if (isdigit((unsigned char) name[0])) {
	ERR(interp, "NAME", "bad type name \"%s\"", name);
	return TCL_ERROR;
    }
    for (q = name; *q != '\0'; q++) {
	if (!TclTypeIsNameChar(*q)) {
	    ERR(interp, "NAME", "bad type name \"%s\"", name);
	    return TCL_ERROR;
	}
    }
    if (strcmp(name, "type") == 0) {
	ERR(interp, "NAME", "type \"type\" is reserved: it names the kind of a "
		"parameter, as in {type}T");
	return TCL_ERROR;
    }
    if (Tcl_FindHashEntry(&d->generics, full) != NULL) {
	ERR(interp, "NAME", "type \"%s\" is already defined", full);
	return TCL_ERROR;
    }
    if (Tcl_FindHashEntry(&d->names, full) != NULL) {
	ERR(interp, "NAME", "type \"%s\" is %s", full,
		strcmp(name, "int") == 0 || strcmp(name, "double") == 0
		|| strcmp(name, "string") == 0 || strcmp(name, "list") == 0
		|| strcmp(name, "dict") == 0 || strcmp(name, "array") == 0
		|| strcmp(name, "var") == 0
		? "reserved" : "already defined");
	return TCL_ERROR;
    }
    return TCL_OK;
}

static int
TypeDefine(Tcl_Interp *interp, TypeData *d, Tcl_Obj *nameObj, Tcl_Obj *defObj,
	int alias)
{
    const char *name = Tcl_GetString(nameObj);
    Tcl_DString ds;
    TypeEnv env;
    TclType *into = NULL, *res = NULL;
    const TclType *stack[64];
    int isNew;
    const char *text;

    if (strchr(name, '(') != NULL) {
	/* type def matrix({int}i, {int}j) {...} : un type paramétré. */

	int rc;

	text = DefinitionText(interp, defObj, &ds);
	rc = TclTypesDefineGeneric(interp, d, name, (Tcl_Size) strlen(name),
		text, Tcl_DStringLength(&ds), alias);
	Tcl_DStringFree(&ds);
	return rc;
    }
    if (CheckNewName(interp, d, name) != TCL_OK) {
	return TCL_ERROR;
    }
    text = DefinitionText(interp, defObj, &ds);
    memset(&env, 0, sizeof(env));
    env.d = d;
    if (!alias) {
	into = NewType(d, TCLT_STRING, name);
	into->nominal = 1;
	env.selfName = into->name;		/* auto-référence permise */
	env.self = into;
	env.into = into;
    }
    if (TclCompileType(interp, text, Tcl_DStringLength(&ds), &env)
	    != TCL_OK) {
	Tcl_DStringFree(&ds);
	return TCL_ERROR;
    }
    res = env.result;
    Tcl_DStringFree(&ds);
    if (!alias) {
	if (res == into && into->kind == TCLT_STRING && into->nfields == 0) {
	    ERR(interp, "SYNTAX", "type \"%s\" cannot be defined as itself",
		    name);
	    return TCL_ERROR;
	}
	if (res != into) {
	    CopyInto(into, res);
	}
	if (!Inhabited(into, stack, 0)) {
	    ERR(interp, "RECURSIVE", "type \"%s\" has no finite value: every "
		    "recursive reference must go through a sum variant or a "
		    "collection", name);
	    return TCL_ERROR;
	}
	res = into;
    }
    Tcl_SetHashValue(Tcl_CreateHashEntry(&d->names, name, &isNew), res);
    d->gen++;
    return TCL_OK;
}

static int
TypeConvertCmd(Tcl_Interp *interp, TypeData *d, Tcl_Obj *fromObj,
	Tcl_Obj *toObj, Tcl_Obj *lambda)
{
    char key[2 * 128 + 2], side[2][128];
    int isNew, i;
    Tcl_HashEntry *hPtr;
    Tcl_Obj *objs[2];

    /*
     * Chaque côté est un type défini, ou une FAMILLE (type def paramétré,
     * « grandeur » pour grandeur(L, 0.001)) : la règle vaut alors pour
     * toutes ses instances, et sa lambda reçoit en plus les paramètres
     * de l'instance (un produit) : {x de vers}, {x de} ou {x vers}.
     */
    objs[0] = fromObj;
    objs[1] = toObj;
    {
	/*
	 * Deux variantes d'une même somme : type convert S/a S/b {{x} ...}.
	 * La règle sert à la lecture d'une variante inactive ($v(b)) et au
	 * cast explicite {S.b}$v ; elle n'intervient jamais dans la déduction.
	 */
	TclType *vs[2] = {NULL, NULL};
	Tcl_Size vi[2] = {-1, -1};
	int nv = 0;

	for (i = 0; i < 2; i++) {
	    const char *nm = Tcl_GetString(objs[i]);
	    const char *dot = strrchr(nm, '/');

	    if (dot != NULL && TclTypesFindName(interp, d, &d->names, nm, -1,
		    NULL, NULL) == NULL) {
		Tcl_HashEntry *h;

		h = TclTypesFindName(interp, d, &d->names, nm, dot - nm, NULL,
			NULL);
		if (h != NULL && Tcl_GetHashValue(h) != NULL
			&& ((TclType *) Tcl_GetHashValue(h))->kind == TCLT_SUM) {
		    vs[i] = (TclType *) Tcl_GetHashValue(h);
		    vi[i] = TclTypeFieldIndex(vs[i], dot + 1);
		    if (vi[i] < 0) {
			ERR(interp, "UNKNOWN", "type convert: %s has no variant "
				"\"%s\"", vs[i]->name, dot + 1);
			return TCL_ERROR;
		    }
		    nv++;
		}
	    }
	}
	if (nv > 0) {
	    if (nv != 2 || vs[0] != vs[1]) {
		ERR(interp, "SYNTAX", "type convert between variants needs two "
			"variants of the same sum, as in S/a S/b, not \"%s\" and "
			"\"%s\"", Tcl_GetString(fromObj), Tcl_GetString(toObj));
		return TCL_ERROR;
	    }
	    if (vi[0] == vi[1]) {
		ERR(interp, "SYNTAX", "type convert: \"%s\" and \"%s\" are the "
			"same variant", Tcl_GetString(fromObj),
			Tcl_GetString(toObj));
		return TCL_ERROR;
	    }
	    snprintf(key, sizeof(key), "%s/%s\1%s/%s", vs[0]->name,
		    Tcl_GetString(vs[0]->fields[vi[0]].name), vs[1]->name,
		    Tcl_GetString(vs[1]->fields[vi[1]].name));
	    goto store;
	}
    }
    for (i = 0; i < 2; i++) {
	const char *nm = Tcl_GetString(objs[i]);
	Tcl_HashEntry *h = TclTypesFindName(interp, d, &d->names, nm, -1,
		NULL, NULL);

	if (h != NULL && Tcl_GetHashValue(h) != NULL) {
	    snprintf(side[i], sizeof(side[i]), "%s",
		    ((TclType *) Tcl_GetHashValue(h))->name);
	} else if ((h = TclTypesFindName(interp, d, &d->generics, nm, -1,
		NULL, NULL)) != NULL) {
	    snprintf(side[i], sizeof(side[i]), "@%s",
		    (const char *) Tcl_GetHashKey(&d->generics, h));
	} else {
	    ERR(interp, "UNKNOWN", "type convert needs two defined types or "
		    "type families, not \"%s\"", nm);
	    return TCL_ERROR;
	}
    }
    snprintf(key, sizeof(key), "%s\1%s", side[0], side[1]);
  store:
    hPtr = Tcl_CreateHashEntry(&d->converts, key, &isNew);
    if (!isNew) {
	Tcl_DecrRefCount((Tcl_Obj *) Tcl_GetHashValue(hPtr));
    }
    lambda = Tcl_DuplicateObj(lambda);
    Tcl_IncrRefCount(lambda);
    Tcl_SetHashValue(hPtr, lambda);
    return TCL_OK;
}

/*
 * "type get valeur" : le type d'une valeur (donc d'une variable : type get
 * $L). Le résultat est le nom du type ({int}n -> int, {list<int>}L ->
 * list<int>, {Complex}z -> Complex). Pour une somme, la variante suit :
 * Val.i. Une valeur sans annotation n'a pas de
 * type : le résultat est la chaîne vide ; une annotation brute {texte}
 * rend son texte. Pour tester le type d'une variable par son nom, utiliser
 * l'opérateur "is" de expr.
 */

static int
TypeGetCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "value");
	return TCL_ERROR;
    }
    /* Le type résolu seul ; les notes se lisent avec « note get ». */
    Tcl_SetObjResult(interp, TclAnnotDisplay(interp, objv[2], 0));
    return TCL_OK;
}

/*
 * BinRepr --
 *
 *	Représentation binaire d'un type, sous forme de liste Tcl :
 *	    uint SIZE END | sint SIZE END | float SIZE END    (octets)
 *	    bits SIZE END    bitarray(n), n multiple de 8
 *	    bytes N | str N ENC | cstring ENC       (ENC : nom d'encodage Tcl)
 *	    lit N            somme de littéraux de même longueur
 *	    array N R        list(N).T
 *	    product NAME {{FIELD R HASDEFAULT} ...}
 *	    tagged FIELD {{VARIANT R} ...}           S($champ)
 *	    at EXPR R        at(EXPR).T
 *	où N (taille, nombre) est un entier, {prefix R} (lu juste avant) ou
 *	{expr TEXTE} (calculé sur des champs déjà lus). `vis` liste les champs
 *	déjà lus et visibles (le produit courant, puis les englobants) : une
 *	expression ne peut citer qu'eux.
 *	Rend 0 et laisse *objPtr à NULL si le type n'en a pas.
 */

static int BinRepr(Tcl_Interp *interp, TclType *tp, int depth, Tcl_Obj *vis,
	Tcl_Obj **objPtr);
static int BinReprBody(Tcl_Interp *interp, TclType *tp, int depth,
	Tcl_Obj *vis, Tcl_Obj **objPtr);

/*
 * LinkRepr --
 *
 *	link ORIGINE REPR NULL CIBLE OPT   pour *(...).T. REPR est la
 *	représentation de l'entier ; NULL le texte de la valeur nulle, ou
 *	"none" ; CIBLE la représentation de T. Si T est une somme
 *	{U}some, {unit}none, CIBLE est celle de U et OPT le nom de la somme
 *	(sinon OPT est vide).
 */

static int LinkReprBody(Tcl_Interp *interp, TclType *tp, int depth,
	Tcl_Obj *vis, Tcl_Obj **objPtr);

/* Un lien qui se retrouve lui-même dans sa propre cible (liste chaînée,
 * arbre) : la seconde occurrence est la représentation {linkref NOM}, que
 * type binary développe à la demande. */

static int
LinkRepr(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    TypeData *d = GetData(interp);
    int i, rc;
    Tcl_Obj *r;

    for (i = 0; i < d->nLinkStack; i++) {
	if (d->linkStack[i] == tp) {
	    r = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("linkref", -1));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->name, -1));
	    *objPtr = r;
	    return TCL_OK;
	}
    }
    if (d->nLinkStack >= 32) {
	ERR(interp, "BIN", "type %s is too deeply nested for a binary layout",
		tp->name);
	return TCL_ERROR;
    }
    d->linkStack[d->nLinkStack++] = tp;
    rc = LinkReprBody(interp, tp, depth, vis, objPtr);
    d->nLinkStack--;
    return rc;
}

static int
LinkReprBody(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    TclBinLink *lk = tp->binLink;
    TclType *target = lk->target;
    Tcl_Obj *reprR = NULL, *targR = NULL, *r;
    const char *optName = "";
    const char *nullText = lk->nullVal;
    Tcl_Size i;

    if (BinRepr(interp, lk->repr, depth + 1, vis, &reprR) != TCL_OK
	    || reprR == NULL) {
	ERR(interp, "BIN", "%s: the address type %s has no binary "
		"representation", tp->name, lk->repr->name);
	return TCL_ERROR;
    }
    if (target->kind == TCLT_SUM && target->binTag == NULL
	    && target->binLink == NULL && target->nfields == 2) {
	TclType *some = NULL;
	int hasNone = 0;

	for (i = 0; i < target->nfields; i++) {
	    const char *nm = Tcl_GetString(target->fields[i].name != NULL
		    ? target->fields[i].name : target->fields[i].literal);

	    if (strcmp(nm, "some") == 0) {
		some = target->fields[i].type;
	    } else if (strcmp(nm, "none") == 0) {
		hasNone = 1;
	    }
	}
	if (some == NULL || !hasNone) {
	    Tcl_DecrRefCount(reprR);
	    ERR(interp, "BIN", "%s: a link to a sum needs the variants "
		    "{T}some and \"none\"", tp->name);
	    return TCL_ERROR;
	}
	optName = tp->name;
	if (nullText == NULL) {
	    nullText = "0";
	}
	if (BinRepr(interp, some, depth + 1, vis, &targR) != TCL_OK) {
	    Tcl_DecrRefCount(reprR);
	    return TCL_ERROR;
	}
    } else {
	/* la cible, avec sa propre décoration (un lien, at...) */

	Tcl_Obj *vis2 = vis;

	if (target->binLink != NULL || target->binAt != NULL
		|| target->binTag != NULL) {
	    if (BinRepr(interp, target, depth + 1, vis2, &targR) != TCL_OK) {
		Tcl_DecrRefCount(reprR);
		return TCL_ERROR;
	    }
	} else if (BinReprBody(interp, target, depth + 1, vis2, &targR)
		!= TCL_OK) {
	    Tcl_DecrRefCount(reprR);
	    return TCL_ERROR;
	}
    }
    if (targR == NULL) {
	Tcl_DecrRefCount(reprR);
	ERR(interp, "BIN", "%s: the target %s has no binary representation",
		tp->name, target->name);
	return TCL_ERROR;
    }
    r = Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("link", -1));
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(lk->origin, -1));
    Tcl_ListObjAppendElement(NULL, r, reprR);
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
	    nullText != NULL ? nullText : "none", -1));
    Tcl_ListObjAppendElement(NULL, r, targR);
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(optName, -1));
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
	    lk->ref != NULL ? lk->ref->name : "", -1));
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(target->name, -1));
    *objPtr = r;
    return TCL_OK;
}

/* Les noms $x et ${x} cités par EXPR sont-ils tous dans vis ? */

static int
CheckRefs(
    Tcl_Interp *interp,
    const char *what,
    const char *expr,
    Tcl_Obj *vis)
{
    const char *p;

    for (p = expr; *p != '\0'; p++) {
	const char *q;
	Tcl_Size len, n, i, found = 0;
	Tcl_Obj **v;

	if (*p != '$') {
	    continue;
	}
	q = p + 1;
	if (*q == '{') {
	    const char *close = strchr(q, '}');

	    q++;
	    len = (close != NULL) ? close - q : 0;
	} else {
	    for (len = 0; TclTypeIsNameChar(q[len]); len++) {
		/* vide */
	    }
	}
	if (len == 0) {
	    continue;
	}
	Tcl_ListObjGetElements(NULL, vis, &n, &v);
	for (i = 0; i < n; i++) {
	    Tcl_Size l;
	    const char *nm = Tcl_GetStringFromObj(v[i], &l);

	    if (l == len && memcmp(nm, q, len) == 0) {
		found = 1;
		break;
	    }
	}
	if (!found) {
	    ERR(interp, "BIN", "%s uses $%.*s, which is not a field read "
		    "before it (in this product or an enclosing one)", what,
		    (int) len, q);
	    return TCL_ERROR;
	}
	p = q + len - 1;
    }
    return TCL_OK;
}

/* Taille ou nombre : entier, {prefix R} ou {expr TEXTE}. */

static int
SizeSpec(
    Tcl_Interp *interp,
    TclType *tp,
    Tcl_Size fixed,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **specPtr)
{
    Tcl_Obj *spec, *sub;

    if (tp->binDyn == NULL) {
	*specPtr = Tcl_NewWideIntObj(fixed);
	return TCL_OK;
    }
    spec = Tcl_NewListObj(0, NULL);
    if (tp->binDyn->kind == TCLDYN_PREFIX) {
	if (BinRepr(interp, tp->binDyn->pre, depth + 1, vis, &sub) != TCL_OK
		|| sub == NULL) {
	    Tcl_DecrRefCount(spec);
	    return TCL_ERROR;
	}
	Tcl_ListObjAppendElement(NULL, spec, Tcl_NewStringObj("prefix", -1));
	Tcl_ListObjAppendElement(NULL, spec, sub);
    } else {
	if (CheckRefs(interp, tp->name, tp->binDyn->expr, vis) != TCL_OK) {
	    Tcl_DecrRefCount(spec);
	    return TCL_ERROR;
	}
	Tcl_ListObjAppendElement(NULL, spec, Tcl_NewStringObj("expr", -1));
	Tcl_ListObjAppendElement(NULL, spec,
		Tcl_NewStringObj(tp->binDyn->expr, -1));
    }
    *specPtr = spec;
    return TCL_OK;
}

static int
BinReprBody(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    static const char *const endName[] = {"auto", "le", "be"};
    Tcl_Obj *r = NULL, *sub, *spec;
    Tcl_Size i, len;

    *objPtr = NULL;
    switch (tp->binKind) {
    case TCLBIN_UINT: case TCLBIN_SINT: case TCLBIN_FLOAT:
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		tp->binKind == TCLBIN_UINT ? "uint"
		: tp->binKind == TCLBIN_SINT ? "sint" : "float", -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj(tp->binSize));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		endName[tp->binEnd], -1));
	*objPtr = r;
	return TCL_OK;
    case TCLBIN_BYTES: case TCLBIN_STR:
	if (SizeSpec(interp, tp, tp->binSize, depth, vis, &spec) != TCL_OK) {
	    return TCL_ERROR;
	}
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		tp->binKind == TCLBIN_BYTES ? "bytes" : "str", -1));
	Tcl_ListObjAppendElement(NULL, r, spec);
	if (tp->binKind == TCLBIN_STR) {
	    Tcl_ListObjAppendElement(NULL, r,
		    Tcl_NewStringObj(tp->binEnc, -1));
	}
	*objPtr = r;
	return TCL_OK;
    case TCLBIN_CSTRING:
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("cstring", -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->binEnc, -1));
	*objPtr = r;
	return TCL_OK;
    default:
	break;
    }
    if (tp->kind == TCLT_INT && tp->bitWidth > 0) {
	if (tp->bitWidth % 8 == 0) {
	    r = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("bits", -1));
	    Tcl_ListObjAppendElement(NULL, r,
		    Tcl_NewWideIntObj(tp->bitWidth / 8));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		    endName[tp->binEnd], -1));
	    *objPtr = r;
	}
	return TCL_OK;
    }
    switch (tp->kind) {
    case TCLT_SUM:
	if (tp->binTag != NULL) {
	    Tcl_Obj *vs = Tcl_NewListObj(0, NULL);

	    Tcl_DString ref;
	    int rc;

	    Tcl_DStringInit(&ref);
	    if (tp->binTag[0] != '=') {
		Tcl_DStringAppend(&ref, "$", 1);
		Tcl_DStringAppend(&ref, tp->binTag, TCL_AUTO_LENGTH);
	    }
	    rc = CheckRefs(interp, tp->name, Tcl_DStringValue(&ref), vis);
	    Tcl_DStringFree(&ref);
	    if (rc != TCL_OK) {
		Tcl_DecrRefCount(vs);
		return TCL_ERROR;
	    }
	    for (i = 0; i < tp->nfields; i++) {
		Tcl_Obj *item = Tcl_NewListObj(0, NULL);

		if (BinRepr(interp, tp->fields[i].type, depth + 1, vis, &sub)
			!= TCL_OK) {
		    Tcl_DecrRefCount(item);
		    Tcl_DecrRefCount(vs);
		    return TCL_ERROR;
		}
		if (sub == NULL) {
		    ERR(interp, "BIN", "variant %s of %s has no binary "
			    "representation", Tcl_GetString(tp->fields[i].name),
			    tp->name);
		    Tcl_DecrRefCount(item);
		    Tcl_DecrRefCount(vs);
		    return TCL_ERROR;
		}
		Tcl_ListObjAppendElement(NULL, item, tp->fields[i].name);
		Tcl_ListObjAppendElement(NULL, item, sub);
		Tcl_ListObjAppendElement(NULL, vs, item);
	    }
	    r = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("tagged", -1));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->binTag, -1));
	    Tcl_ListObjAppendElement(NULL, r, vs);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->name, -1));
	    *objPtr = r;
	    return TCL_OK;
	}
	/* Somme de littéraux de même longueur (une constante, "MZ") */
	len = -1;
	for (i = 0; i < tp->nfields; i++) {
	    Tcl_Size l;

	    if (tp->fields[i].type != NULL || tp->fields[i].literal == NULL) {
		return TCL_OK;
	    }
	    l = Tcl_GetCharLength(tp->fields[i].literal);
	    if (len >= 0 && l != len) {
		return TCL_OK;
	    }
	    len = l;
	}
	if (len >= 0) {
	    /* len == 0 : le littéral vide {""} occupe 0 octet (« unit ») */

	    r = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("lit", -1));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj(len));
	    *objPtr = r;
	}
	return TCL_OK;
    case TCLT_LIST:
	if (tp->arity >= 0 || tp->binDyn != NULL) {
	    if (SizeSpec(interp, tp, tp->arity, depth, vis, &spec)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    if (BinRepr(interp, tp->elem, depth + 1, vis, &sub) != TCL_OK) {
		Tcl_DecrRefCount(spec);
		return TCL_ERROR;
	    }
	    if (sub != NULL) {
		r = Tcl_NewListObj(0, NULL);
		Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("array", -1));
		Tcl_ListObjAppendElement(NULL, r, spec);
		Tcl_ListObjAppendElement(NULL, r, sub);
		*objPtr = r;
	    } else {
		Tcl_DecrRefCount(spec);
	    }
	}
	return TCL_OK;
    case TCLT_PRODUCT: {
	Tcl_Obj *flds = Tcl_NewListObj(0, NULL);
	Tcl_Obj *vis2 = Tcl_DuplicateObj(vis);

	for (i = 0; i < tp->nfields; i++) {
	    Tcl_Obj *fr, *item;
	    const TclTypeField *f = &tp->fields[i];

	    fr = NULL;
	    if (f->type != NULL && f->type->binLink != NULL) {
		/* La cible d'un lien est lue après tous les champs du produit :
		 * elle peut citer ceux qui suivent. */

		Tcl_Obj *visAll = Tcl_DuplicateObj(vis2);
		Tcl_Size j;
		int rc;

		for (j = i + 1; j < tp->nfields; j++) {
		    if (tp->fields[j].name != NULL) {
			Tcl_ListObjAppendElement(NULL, visAll,
				tp->fields[j].name);
		    }
		}
		rc = BinRepr(interp, f->type, depth + 1, visAll, &fr);
		Tcl_DecrRefCount(visAll);
		if (rc != TCL_OK) {
		    Tcl_DecrRefCount(flds);
		    Tcl_DecrRefCount(vis2);
		    return TCL_ERROR;
		}
	    } else if (f->type != NULL
		    && BinRepr(interp, f->type, depth + 1, vis2, &fr)
		    != TCL_OK) {
		Tcl_DecrRefCount(flds);
		Tcl_DecrRefCount(vis2);
		return TCL_ERROR;
	    }
	    item = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, item, f->name != NULL ? f->name
		    : Tcl_NewObj());
	    Tcl_ListObjAppendElement(NULL, item,
		    fr != NULL ? fr : Tcl_NewStringObj("none", -1));
	    Tcl_ListObjAppendElement(NULL, item, Tcl_NewIntObj(
		    f->defval != NULL || f->defcmd != NULL));
	    Tcl_ListObjAppendElement(NULL, flds, item);
	    if (f->name != NULL) {
		Tcl_ListObjAppendElement(NULL, vis2, f->name);
	    }
	}
	Tcl_DecrRefCount(vis2);
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("product", -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->name, -1));
	Tcl_ListObjAppendElement(NULL, r, flds);
	*objPtr = r;
	return TCL_OK;
    }
    default:
	return TCL_OK;
    }
}

static int
BinRepr(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    Tcl_Obj *inner, *r;

    *objPtr = NULL;
    if (depth > 32) {
	ERR(interp, "BIN", "type %s is too deeply nested (or recursive) for "
		"a binary layout", tp->name);
	return TCL_ERROR;
    }
    if (tp->binLink != NULL) {
	return LinkRepr(interp, tp, depth, vis, objPtr);
    }
    if (BinReprBody(interp, tp, depth, vis, &inner) != TCL_OK) {
	return TCL_ERROR;
    }
    if (tp->binAt != NULL && inner != NULL) {
	if (CheckRefs(interp, tp->name, tp->binAt, vis) != TCL_OK) {
	    Tcl_DecrRefCount(inner);
	    return TCL_ERROR;
	}
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("at", -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->binAt, -1));
	Tcl_ListObjAppendElement(NULL, r, inner);
	inner = r;
    }
    *objPtr = inner;
    return TCL_OK;
}

/*
 * type binary : la représentation binaire d'un type, et la porte d'entrée de
 * la couche Tcl (layout/filebinary.tcl) qui lit et écrit des octets.
 *
 *   type binary T                     la représentation de T (forme nue)
 *   type binary {what?}T              idem
 *   type binary {sizeof?}T ?opts?     la taille en octets de T
 *   type binary {is?}T DATA ?opts?    DATA est-elle valide pour T ? (0 ou 1)
 *   type binary decode|encode|deref|space ...
 *
 * Les interrogations sont des annotations LOCALES (voir CONCEPTION-
 * annotations.md) : un texte terminé par "?" n'est jamais un nom de type, donc
 * jamais un cast. Elles s'adressent à cette commande seule, qui lit
 * l'annotation brute de son argument. Une annotation inconnue qui se termine
 * par "?" est une erreur (faute de frappe probable) ; toute autre est ignorée.
 * Les verbes d'action passent à la couche Tcl (::fb::filebinary), qui doit
 * être chargée.
 */

static const char *const binVerbs[] = {
    "decode", "encode", "deref", "space", NULL
};

static int
BinCallFb(Tcl_Interp *interp, const char *cmd, Tcl_Obj *typeObj,
	Tcl_Size nrest, Tcl_Obj *const *rest, const char *verb)
{
    Tcl_Obj **argv;
    Tcl_Size n = 0, i;
    int rc;

    if (Tcl_FindCommand(interp, cmd, NULL, 0) == NULL) {
	ERR(interp, "BIN", "type binary: the binary layer is not loaded "
		"(source layout/filebinary.tcl)");
	return TCL_ERROR;
    }
    argv = (Tcl_Obj **) Tcl_Alloc((size_t) (nrest + 3) * sizeof(Tcl_Obj *));
    argv[n++] = Tcl_NewStringObj(cmd, -1);
    if (verb != NULL) {
	argv[n++] = Tcl_NewStringObj(verb, -1);
    }
    if (typeObj != NULL) {
	argv[n++] = typeObj;
    }
    for (i = 0; i < nrest; i++) {
	argv[n++] = rest[i];
    }
    for (i = 0; i < n; i++) {
	Tcl_IncrRefCount(argv[i]);
    }
    rc = Tcl_EvalObjv(interp, n, argv, 0);
    for (i = 0; i < n; i++) {
	Tcl_DecrRefCount(argv[i]);
    }
    Tcl_Free(argv);
    return rc;
}

/* --------------------------------------------------------------------
 * Codec C de « type binary encode / decode »
 * --------------------------------------------------------------------
 *
 * Entiers u/s de 1, 2, 4 ou 8 octets, flottants de 4 ou 8 octets, produits,
 * listes de taille fixe (list(N).T), chaînes fixes et à zéro final, sommes
 * de littéraux et balisées (v16a) ; tailles et nombres dynamiques : préfixe
 * (string(utf-8,int(u,16,be)), list(int(u,8)).T) ou expression entière sur
 * les champs déjà lus ($len, $len - 4, ($a + $b) * 2) ; at(EXPR).T ; liens
 * *(ORIGINE,REPR).T (origines //, ., ./, ../, cibles quelconques, opt(T))
 * (v16d). Même disposition que la couche Tcl (layout/filebinary.tcl) :
 * remplissage avant chaque champ jusqu'à son alignement, et à la fin d'un
 * produit jusqu'au sien ; alignement d'un scalaire = la plus grande
 * puissance de 2 <= sa taille, plafonnée par -align. Le reste (bitarray,
 * référentiels nommés, -linkdepth fini, -dedupe, lien nul d'un champ à
 * défaut, $h(off) dans une expression, valeur non typée, toute erreur)
 * rend TCL_CONTINUE : la couche Tcl s'en charge, avec ses messages.
 * La variable globale tcl_typebinaryc = 0 désactive le codec (comparaisons).
 */

typedef struct {
    unsigned char *p;
    size_t len, cap;
} BinBuf;

static void
BinBufPut(BinBuf *b, const void *src, size_t n)
{
    if (b->len + n > b->cap) {
	size_t nc = b->cap ? b->cap : 256;

	while (nc < b->len + n) {
	    nc *= 2;
	}
	b->p = (unsigned char *) Tcl_Realloc(b->p, nc);
	b->cap = nc;
    }
    if (src != NULL) {
	memcpy(b->p + b->len, src, n);
    } else {
	memset(b->p + b->len, 0, n);
    }
    b->len += n;
}

static void
BinBufPad(BinBuf *b, size_t al)
{
    if (al > 1 && b->len % al != 0) {
	BinBufPut(b, NULL, al - b->len % al);
    }
}

/* Le contenu d'une valeur, sous toutes ses couches d'annotation. */
static Tcl_Obj *
BinContent(Tcl_Obj *v)
{
    int depth;

    for (depth = 0; TCL_ANNOT_P(v) && depth < 16; depth++) {
	v = TCL_ANNOT_CONTENT(v);
    }
    return v;
}

static int
BinFastScalar(const TclType *tp)
{
    if (tp->bitWidth > 0 || tp->binDyn != NULL || tp->binAt != NULL
	    || tp->binLink != NULL || tp->binTag != NULL) {
	return 0;
    }
    if ((tp->binKind == TCLBIN_UINT || tp->binKind == TCLBIN_SINT)
	    && (tp->binSize == 1 || tp->binSize == 2 || tp->binSize == 4
	    || tp->binSize == 8)) {
	return 1;
    }
    return tp->binKind == TCLBIN_FLOAT && (tp->binSize == 4
	    || tp->binSize == 8);
}

/*
 * Chaînes couvertes par le codec C : octets ou texte de taille fixe
 * (string(raw,8), string(utf-8,16)), texte terminé par un zéro (cstring),
 * et taille dynamique couverte (BinDynCovered : préfixe, expression).
 */
static int BinDynCovered(const TclBinDyn *dyn);

static int BinExprCovered(const char *text);

static int
BinFastString(const TclType *tp)
{
    if (tp->binAt != NULL || tp->binLink != NULL || tp->binTag != NULL
	    || tp->bitWidth > 0) {
	return 0;
    }
    if ((tp->binKind == TCLBIN_BYTES || tp->binKind == TCLBIN_STR)
	    && (tp->binDyn == NULL ? tp->binSize >= 0
		: BinDynCovered(tp->binDyn))
	    && (tp->binKind == TCLBIN_BYTES || tp->binEnc != NULL)) {
	return 1;
    }
    return tp->binKind == TCLBIN_CSTRING && tp->binEnc != NULL;
}

/* Somme de littéraux de même longueur ("MZ", "PE\0\0") : longueur, ou -1. */
static Tcl_Size
BinFastLit(const TclType *tp)
{
    Tcl_Size i, len = -1, l;

    if (tp->kind != TCLT_SUM || tp->binTag != NULL || tp->nfields < 1
	    || tp->binAt != NULL || tp->binLink != NULL) {
	return -1;
    }
    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type != NULL || tp->fields[i].literal == NULL) {
	    return -1;
	}
	l = Tcl_GetCharLength(tp->fields[i].literal);
	if (len >= 0 && l != len) {
	    return -1;
	}
	len = l;
    }
    return len;
}

/* Largeur du zéro final d'un cstring : 2 pour utf-16 et ucs-2. */
static int
BinNulWidth(const char *enc)
{
    return (enc != NULL && (strncmp(enc, "utf-16", 6) == 0
	    || strncmp(enc, "ucs-2", 5) == 0)) ? 2 : 1;
}

/* Variante d'une somme balisée nommée par le texte tv (comme tagEq). */
static int
BinTagMatch(const TclType *sum, const char *tv)
{
    Tcl_Obj *t = Tcl_NewStringObj(tv, -1);
    Tcl_WideInt wt, wv;
    int tIsInt, v, r = -1;

    Tcl_IncrRefCount(t);
    tIsInt = (Tcl_GetWideIntFromObj(NULL, t, &wt) == TCL_OK);
    for (v = 0; v < (int) sum->nfields && r < 0; v++) {
	Tcl_Obj *name = sum->fields[v].name;

	if (name == NULL) {
	    continue;
	}
	if (strcmp(Tcl_GetString(name), tv) == 0
		|| (tIsInt && Tcl_GetWideIntFromObj(NULL, name, &wv) == TCL_OK
		&& wv == wt)) {
	    r = v;
	}
    }
    Tcl_DecrRefCount(t);
    return r;
}

/* La variante choisie par la balise : champ déjà lu ou écrit du produit
 * englobant (vals[0..nvals-1]), ou constante =texte ; -1 sinon. */
static int
BinTagVariant(const TclType *sum, const TclType *encl, Tcl_Obj **vals,
	Tcl_Size nvals)
{
    if (sum->binTag[0] == '=') {
	return BinTagMatch(sum, sum->binTag + 1);
    }
    if (encl == NULL) {
	return -1;
    }
    return TclTypeTagVariantFrom(encl, nvals, vals, nvals);
}

/* Contexte d'un encodage : options et mémo des alignements par type. */
#define BIN_MEMO 16
typedef struct {
    size_t off;
    BinBuf buf;
} BinLate;

typedef struct {
    size_t cap;
    int bigDefault, hostBig, nmemo;
    BinBuf *out;
    const TclType *memoT[BIN_MEMO];
    size_t memoA[BIN_MEMO];
    BinLate *late;		/* at(...) : posées à la fin, dans l'ordre */
    int nlate, maxlate;
    size_t wbase;		/* position de out dans la sortie (at(...)) */
    size_t *starts;		/* débuts des structures englobantes */
    int nstarts, maxstarts;
    struct BinPend *pend;	/* liens : cibles à écrire après la valeur */
    int npend, maxpend;
} BinCtx;

/* Une cible de lien en attente (encodage) : écrite après la valeur, puis
 * son adresse reportée à patch (comme flushLinks de la couche Tcl). */
typedef struct BinPend {
    size_t patch, origin;
    const TclType *repr, *target;
    Tcl_Obj *payload;		/* référence tenue */
    const TclType *encl;	/* produit dont les champs sont la portée */
    Tcl_Obj *scope;		/* ses champs (liste), référence tenue, ou NULL */
    int fin;
} BinPend;

static void
BinStartPush(size_t **sp, int *n, int *max, size_t pos)
{
    if (*n == *max) {
	*max = *max ? 2 * *max : 8;
	*sp = (size_t *) Tcl_Realloc(*sp, *max * sizeof(size_t));
    }
    (*sp)[(*n)++] = pos;
}

static void
BinPendFree(BinCtx *c, int from)
{
    int k;

    for (k = from; k < c->npend; k++) {
	Tcl_DecrRefCount(c->pend[k].payload);
	if (c->pend[k].scope != NULL) {
	    Tcl_DecrRefCount(c->pend[k].scope);
	}
    }
    c->npend = from;
}

/*
 * Liens *(ORIGINE,REPR).T dans le codec C : origines //, ., ./, ../, ../../
 * (pas les référentiels nommés), adresse entière de 1, 2, 4 ou 8 octets,
 * cible quelconque couverte, opt(T) ({T}some, {unit}none). Pas de
 * -linkdepth fini, ni de -dedupe, ni de lien de frontière, ni de lien nul
 * hors opt (champ à défaut) : la couche Tcl.
 */
static int
BinOriginPos(const char *origin, const size_t *starts, int nstarts,
	size_t here, size_t top, size_t *posPtr)
{
    size_t len = strlen(origin), k;
    int i;

    if (strcmp(origin, "//") == 0) {
	*posPtr = top;
	return 1;
    }
    if (strcmp(origin, ".") == 0) {
	*posPtr = here;
	return 1;
    }
    if (strcmp(origin, "./") == 0) {
	*posPtr = nstarts ? starts[nstarts - 1] : top;
	return 1;
    }
    if (len == 0 || len % 3 != 0) {
	return 0;
    }
    for (k = 0; k < len; k += 3) {
	if (strncmp(origin + k, "../", 3) != 0) {
	    return 0;			/* un référentiel nommé : couche Tcl */
	}
    }
    i = nstarts - 1 - (int) (len / 3);
    if (i < 0) {
	return 0;			/* le message : couche Tcl */
    }
    *posPtr = starts[i];
    return 1;
}

static int
BinOriginCovered(const char *origin)
{
    size_t len = strlen(origin), k;

    if (strcmp(origin, "//") == 0 || strcmp(origin, ".") == 0
	    || strcmp(origin, "./") == 0) {
	return 1;
    }
    if (len == 0 || len % 3 != 0) {
	return 0;
    }
    for (k = 0; k < len; k += 3) {
	if (strncmp(origin + k, "../", 3) != 0) {
	    return 0;
	}
    }
    return 1;
}

/* Lien vers opt(T) : le type T de {T}some (et les indices des variantes),
 * ou NULL (comme LinkReprBody). */
static const TclType *
BinLinkSome(const TclType *tp, int *someIdx, int *noneIdx)
{
    const TclType *t = tp->binLink->target, *some = NULL;
    Tcl_Size i;
    int hasNone = 0;

    if (t->kind != TCLT_SUM || t->binTag != NULL || t->binLink != NULL
	    || t->nfields != 2) {
	return NULL;
    }
    for (i = 0; i < t->nfields; i++) {
	const char *nm = t->fields[i].name ? Tcl_GetString(t->fields[i].name)
		: t->fields[i].literal ? Tcl_GetString(t->fields[i].literal)
		: "";			/* v16w : "none" est un littéral */

	if (strcmp(nm, "some") == 0) {
	    some = t->fields[i].type;
	    if (someIdx) {
		*someIdx = (int) i;
	    }
	} else if (strcmp(nm, "none") == 0) {
	    hasNone = 1;
	    if (noneIdx) {
		*noneIdx = (int) i;
	    }
	}
    }
    return hasNone ? some : NULL;
}

/* La valeur nulle d'un lien (texte), ou NULL s'il n'en a pas. */
static const char *
BinLinkNull(const TclType *tp)
{
    if (tp->binLink->nullVal != NULL) {
	return tp->binLink->nullVal;
    }
    return BinLinkSome(tp, NULL, NULL) != NULL ? "0" : NULL;
}

static size_t BinFastAlign(const TclType *tp, size_t cap, int depth);

static size_t
BinAlignOf(BinCtx *c, const TclType *tp, int depth)
{
    int k;
    size_t a;

    for (k = 0; k < c->nmemo; k++) {
	if (c->memoT[k] == tp) {
	    return c->memoA[k];
	}
    }
    a = BinFastAlign(tp, c->cap, depth);
    if (c->nmemo < BIN_MEMO) {
	c->memoT[c->nmemo] = tp;
	c->memoA[c->nmemo++] = a;
    }
    return a;
}

/* Les cibles des liens atteignables depuis tp sont-elles couvertes ?
 * (BinFastAlign ne suit pas les liens : une liste chaînée est récursive) */
static int
BinLinksCovered(const TclType *tp, size_t cap, const TclType **seen,
	int *nseen, int depth)
{
    Tcl_Size i;
    int k;

    if (tp == NULL || depth > 64) {
	return 0;
    }
    for (k = 0; k < *nseen; k++) {
	if (seen[k] == tp) {
	    return 1;
	}
    }
    if (*nseen >= 64) {
	return 0;
    }
    seen[(*nseen)++] = tp;
    if (tp->binLink != NULL) {
	const TclType *t = BinLinkSome(tp, NULL, NULL);

	if (t == NULL) {
	    t = tp->binLink->target;
	}
	return BinFastAlign(t, cap, 0) != 0
		&& BinLinksCovered(t, cap, seen, nseen, depth + 1);
    }
    if (tp->binAt != NULL) {
	return BinLinksCovered(tp->binAtBody, cap, seen, nseen, depth + 1);
    }
    if (tp->kind == TCLT_LIST && tp->elem != NULL) {
	return BinLinksCovered(tp->elem, cap, seen, nseen, depth + 1);
    }
    if (tp->kind == TCLT_PRODUCT || (tp->kind == TCLT_SUM
	    && tp->binTag != NULL)) {
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type != NULL && !BinLinksCovered(
		    tp->fields[i].type, cap, seen, nseen, depth + 1)) {
		return 0;
	    }
	}
    }
    return 1;
}

/* Alignement d'un type couvert ; 0 si le type n'est pas couvert. */
static size_t
BinFastAlign(const TclType *tp, size_t cap, int depth)
{
    Tcl_Size i;
    size_t m = 1, a;

    if (depth > 32) {
	return 0;
    }
    if (tp->binLink != NULL) {
	/* *(ORIGINE,REPR).T : l'adresse ici (la cible : BinLinksCovered) */
	if (tp->binAt != NULL || !BinOriginCovered(tp->binLink->origin)
		|| !BinFastScalar(tp->binLink->repr)) {
	    return 0;
	}
	return BinFastAlign(tp->binLink->repr, cap, depth + 1);
    }
    if (tp->binAt != NULL) {
	/* at(EXPR).T : ailleurs ; alignement 1 ici, comme la couche Tcl */
	return (tp->binAtBody != NULL && tp->binLink == NULL
		&& BinExprCovered(tp->binAt)
		&& BinFastAlign(tp->binAtBody, cap, depth + 1) != 0) ? 1 : 0;
    }
    if (BinFastScalar(tp)) {
	size_t p = 1;

	while (p * 2 <= (size_t) tp->binSize) {
	    p *= 2;
	}
	return (cap <= 1) ? 1 : (p < cap ? p : cap);
    }
    if (BinFastString(tp) || BinFastLit(tp) >= 0) {
	return 1;			/* octets : pas d'alignement */
    }
    if (tp->kind == TCLT_SUM && tp->binTag != NULL && tp->binAt == NULL
	    && tp->binLink == NULL && tp->nfields > 0) {
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type == NULL
		    || BinFastAlign(tp->fields[i].type, cap, depth + 1) == 0) {
		return 0;
	    }
	}
	return 1;			/* comme la couche Tcl (alignOf tagged) */
    }
    if (tp->binAt != NULL || tp->binLink != NULL || tp->binTag != NULL) {
	return 0;
    }
    if (tp->kind == TCLT_LIST && tp->elem != NULL) {
	if (tp->binDyn != NULL && !BinDynCovered(tp->binDyn)) {
	    return 0;
	}
	if (tp->binDyn == NULL && tp->arity < 0) {
	    return 0;			/* liste sans taille : pas binaire */
	}
	return BinFastAlign(tp->elem, cap, depth + 1);
    }
    if (tp->kind == TCLT_PRODUCT && tp->nfields > 0) {
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type == NULL) {
		return 0;
	    }
	    a = BinFastAlign(tp->fields[i].type, cap, depth + 1);
	    if (a == 0) {
		return 0;
	    }
	    if (a > m) {
		m = a;
	    }
	}
	return (cap <= 1) ? 1 : m;
    }
    return 0;
}

/*
 * Cases d'une liste compacte et octets du codec : quand un élément a, sous
 * les options de l'appel (-align, -endian), exactement la disposition de sa
 * case (mêmes scalaires aux mêmes décalages, même taille, boutisme de la
 * machine), une liste en cases s'encode et se décode par copie de ses
 * scalaires, sans objet par élément. Le remplissage reste à zéro.
 */
#define BIN_FLAT_MAX 64

static size_t
BinAlignUp(size_t x, size_t a)
{
    return (a > 1) ? (x + a - 1) / a * a : x;
}

/* Disposition binaire d'un élément, à plat ; nombre de scalaires ou -1. */
static int
BinFlat(BinCtx *c, const TclType *tp, size_t *pos, int depth, int k,
	size_t off[], int size[], int isFloat[])
{
    Tcl_Size i;

    if (depth > 32 || tp->binLink != NULL || tp->binAt != NULL) {
	return -1;			/* un lien, at(...) : pas une case */
    }
    if (BinFastScalar(tp)) {
	int big = tp->binEnd == TCLBIN_BE
		|| (tp->binEnd == TCLBIN_AUTO && c->bigDefault);

	if (big != c->hostBig || k >= BIN_FLAT_MAX) {
	    return -1;
	}
	off[k] = *pos;
	size[k] = (int) tp->binSize;
	isFloat[k] = (tp->binKind == TCLBIN_FLOAT);
	*pos += (size_t) tp->binSize;
	return k + 1;
    }
    if (tp->kind != TCLT_PRODUCT || tp->nfields < 1) {
	return -1;
    }
    for (i = 0; i < tp->nfields; i++) {
	const TclType *ft = tp->fields[i].type;

	if (ft == NULL) {
	    return -1;
	}
	*pos = BinAlignUp(*pos, BinAlignOf(c, ft, depth + 1));
	k = BinFlat(c, ft, pos, depth + 1, k, off, size, isFloat);
	if (k < 0) {
	    return -1;
	}
    }
    *pos = BinAlignUp(*pos, BinAlignOf(c, tp, depth));
    return k;
}

/* Nombre de scalaires (off, size remplis) si les cases de et ont la
 * disposition binaire ; -1 sinon. */
static int
BinCellsMatch(BinCtx *c, const TclType *et, size_t *stridePtr, size_t off[],
	int size[])
{
    size_t coff[BIN_FLAT_MAX], stride, pos = 0;
    int csize[BIN_FLAT_MAX], cfl[BIN_FLAT_MAX], fl[BIN_FLAT_MAX], nc, nb, i;

    nc = TclCompactFlat((TclType *) et, &stride, BIN_FLAT_MAX, coff, csize,
	    cfl);
    if (nc <= 0) {
	return -1;
    }
    nb = BinFlat(c, et, &pos, 1, 0, off, size, fl);
    if (nb != nc || pos != stride) {
	return -1;
    }
    for (i = 0; i < nc; i++) {
	if (off[i] != coff[i] || size[i] != csize[i] || fl[i] != cfl[i]) {
	    return -1;
	}
    }
    *stridePtr = stride;
    return nc;
}

/* Copie les scalaires de n cases (le remplissage de dst reste tel quel). */
static void
BinCopyCells(unsigned char *dst, const unsigned char *src, Tcl_Size n,
	size_t stride, int ns, const size_t off[], const int size[])
{
    Tcl_Size i;
    int k;
    size_t sum = 0;

    for (k = 0; k < ns; k++) {
	sum += (size_t) size[k];
    }
    if (sum == stride) {
	memcpy(dst, src, (size_t) n * stride);	/* sans remplissage : un bloc */
	return;
    }
    for (i = 0; i < n; i++) {
	size_t base = (size_t) i * stride;

	for (k = 0; k < ns; k++) {
	    memcpy(dst + base + off[k], src + base + off[k], (size_t) size[k]);
	}
    }
}

/*
 * Tailles et nombres dynamiques (TclBinDyn) dans le codec C.
 *
 * Expression : le sous-ensemble entier d'expr que la couche Tcl évalue le
 * plus souvent, sur les champs déjà lus ou écrits du produit englobant :
 * $champ, entiers, + - * / % (division et reste au plancher, comme expr),
 * moins unaire, parenthèses. Tout le reste ($h(off), champ d'un produit
 * extérieur, nombre non entier, division par zéro, taille négative) rend
 * TCL_CONTINUE : la couche Tcl, avec ses messages.
 */
typedef struct {
    const char *p;
    const TclType *encl;
    Tcl_Obj **vals;
    Tcl_Size nvals;
    int bad;
} BinExprCtx;

static Tcl_WideInt BinExprSum(BinExprCtx *e);

static void
BinExprSkip(BinExprCtx *e)
{
    while (*e->p == ' ' || *e->p == '\t') {
	e->p++;
    }
}

static Tcl_WideInt
BinExprAtom(BinExprCtx *e)
{
    Tcl_WideInt v = 0;

    BinExprSkip(e);
    if (*e->p == '-') {
	e->p++;
	return -BinExprAtom(e);
    }
    if (*e->p == '+') {
	e->p++;
	return BinExprAtom(e);
    }
    if (*e->p == '(') {
	e->p++;
	v = BinExprSum(e);
	BinExprSkip(e);
	if (*e->p != ')') {
	    e->bad = 1;
	    return 0;
	}
	e->p++;
	return v;
    }
    if (*e->p >= '0' && *e->p <= '9') {
	if (e->p[0] == '0' && e->p[1] != '\0' && strchr("xXbBoO", e->p[1])) {
	    e->bad = 1;			/* 0x10... : la couche Tcl */
	    return 0;
	}
	while (*e->p >= '0' && *e->p <= '9') {
	    if (v > (WIDE_MAX - 9) / 10) {
		e->bad = 1;
		return 0;
	    }
	    v = v * 10 + (*e->p++ - '0');
	}
	return v;
    }
    if (*e->p == '$') {
	const char *q = ++e->p;
	Tcl_Size f, len;

	while (isalnum(UCHAR(*e->p)) || *e->p == '_') {
	    e->p++;
	}
	len = e->p - q;
	if (len == 0 || *e->p == '(' || *e->p == ':' || e->encl == NULL) {
	    e->bad = 1;			/* $h(off), ${x}, ::x : la couche Tcl */
	    return 0;
	}
	for (f = 0; f < e->nvals; f++) {
	    const char *fn = (e->encl->fields[f].name != NULL)
		    ? Tcl_GetString(e->encl->fields[f].name) : NULL;

	    if (fn != NULL && (Tcl_Size) strlen(fn) == len
		    && strncmp(fn, q, (size_t) len) == 0) {
		break;
	    }
	}
	if (f == e->nvals || Tcl_GetWideIntFromObj(NULL,
		BinContent(e->vals[f]), &v) != TCL_OK) {
	    e->bad = 1;
	    return 0;
	}
	return v;
    }
    e->bad = 1;
    return 0;
}

static Tcl_WideInt
BinExprProd(BinExprCtx *e)
{
    Tcl_WideInt v = BinExprAtom(e), w, q;

    for (;;) {
	char op;

	BinExprSkip(e);
	op = *e->p;
	if (e->bad || (op != '*' && op != '/' && op != '%') || e->p[1] == '*') {
	    return v;			/* ** : la couche Tcl */
	}
	e->p++;
	w = BinExprAtom(e);
	if (e->bad) {
	    return 0;
	}
	if (op == '*') {
	    v *= w;
	} else if (w == 0) {
	    e->bad = 1;
	    return 0;
	} else {
	    /* division et reste au plancher, comme expr */
	    q = v / w;
	    if ((v % w != 0) && ((v < 0) != (w < 0))) {
		q--;
	    }
	    v = (op == '/') ? q : v - q * w;
	}
    }
}

static Tcl_WideInt
BinExprSum(BinExprCtx *e)
{
    Tcl_WideInt v = BinExprProd(e), w;

    for (;;) {
	char op;

	BinExprSkip(e);
	op = *e->p;
	if (e->bad || (op != '+' && op != '-')) {
	    return v;
	}
	e->p++;
	w = BinExprProd(e);
	v = (op == '+') ? v + w : v - w;
    }
}

/* L'expression est-elle de la forme couverte ? (syntaxe seulement) */
static int
BinExprCovered(const char *text)
{
    const char *p;

    for (p = text; *p != '\0'; p++) {
	if (strchr("0123456789+-*/%() \t$_", *p) == NULL && !isalnum(UCHAR(*p))) {
	    return 0;
	}
	if (*p == '$' && (p[1] == '{' || !(isalpha(UCHAR(p[1])) || p[1] == '_'))) {
	    return 0;
	}
	if (*p == '*' && p[1] == '*') {
	    return 0;
	}
    }
    return 1;
}

/* Une taille dynamique couverte : préfixe entier 1, 2, 4 ou 8 octets, ou
 * expression de la forme couverte. */
static int
BinDynCovered(const TclBinDyn *dyn)
{
    if (dyn->kind == TCLDYN_PREFIX) {
	return dyn->pre != NULL && BinFastScalar(dyn->pre)
		&& dyn->pre->binKind == TCLBIN_UINT;
    }
    return dyn->kind == TCLDYN_EXPR && dyn->expr != NULL
	    && BinExprCovered(dyn->expr);
}

/* La valeur d'une expression de taille ou de position : TCL_OK, ou
 * TCL_CONTINUE. */
static int
BinExprValue(const char *text, const TclType *encl, Tcl_Obj **vals,
	Tcl_Size nvals, Tcl_WideInt *wantPtr)
{
    BinExprCtx e;
    Tcl_WideInt v;

    e.p = text;
    e.encl = encl;
    e.vals = vals;
    e.nvals = nvals;
    e.bad = 0;
    v = BinExprSum(&e);
    BinExprSkip(&e);
    if (e.bad || *e.p != '\0' || v < 0) {
	return TCL_CONTINUE;
    }
    *wantPtr = v;
    return TCL_OK;
}

static int
BinDynExpr(const TclBinDyn *dyn, const TclType *encl, Tcl_Obj **vals,
	Tcl_Size nvals, Tcl_WideInt *wantPtr)
{
    return BinExprValue(dyn->expr, encl, vals, nvals, wantPtr);
}

static int BinFastEnc(BinCtx *c, const TclType *tp, Tcl_Obj *v,
	const TclType *encl, Tcl_Obj **vals, Tcl_Size nvals, int depth);
static int BinFlushLinks(BinCtx *c);

/* Écriture : n éléments ou octets. Préfixe : écrit (tronqué comme binary
 * format) ; expression : doit valoir n. */
static int
BinDynWrite(BinCtx *c, const TclBinDyn *dyn, Tcl_Size n, const TclType *encl,
	Tcl_Obj **vals, Tcl_Size nvals)
{
    Tcl_WideInt want;
    Tcl_Obj *o;
    int rc;

    if (dyn->kind == TCLDYN_PREFIX) {
	o = Tcl_NewWideIntObj((Tcl_WideInt) n);
	Tcl_IncrRefCount(o);
	rc = BinFastEnc(c, dyn->pre, o, NULL, NULL, 0, 1);
	Tcl_DecrRefCount(o);
	return rc;
    }
    if (BinDynExpr(dyn, encl, vals, nvals, &want) != TCL_OK
	    || want != (Tcl_WideInt) n) {
	return TCL_CONTINUE;		/* le message : couche Tcl */
    }
    return TCL_OK;
}

static int
BinFastEnc(BinCtx *c, const TclType *tp, Tcl_Obj *v, const TclType *encl,
	Tcl_Obj **vals, Tcl_Size nvals, int depth)
{
    BinBuf *out = c->out;
    int bigDefault = c->bigDefault, hostBig = c->hostBig;
    Tcl_Obj **elv, *orig = v;
    Tcl_Size n, i;

    v = BinContent(v);
    if (tp->binLink != NULL) {
	/* *(ORIGINE,REPR).T : l'adresse 0 ici, la cible après la valeur
	 * (BinFlushLinks), son adresse reportée ensuite */
	const TclBinLink *lk = tp->binLink;
	const TclType *target = lk->target, *some;
	Tcl_Obj *payload = orig, *zero;
	TclType *ot = NULL;
	size_t origin;
	int someIdx = -1, noneIdx = -1, var = -1, rc;

	if (lk->ref != NULL && TclAnnotInfo(orig, NULL, &ot, NULL, NULL) == 1
		&& ot == lk->ref) {
	    return TCL_CONTINUE;	/* lien de frontière : couche Tcl */
	}
	some = BinLinkSome(tp, &someIdx, &noneIdx);
	if (some != NULL) {
	    Tcl_Obj *content = NULL;

	    if (TclAnnotInfo(orig, &content, &ot, &var, NULL) != 1) {
		/* champ d'un produit : contenu nu, la variante se déduit
		 * (comme la lecture $x(champ) de la couche Tcl) */
		Tcl_Size ln = 1;

		ot = lk->target;
		content = v;
		var = -1;
		if (Tcl_ListObjLength(NULL, content, &ln) != TCL_OK) {
		    return TCL_CONTINUE;
		}
		if (ln > 0) {
		    var = someIdx;	/* none est "" : un contenu non vide est
					 * some (sa forme : à l'encodage) ; pas de
					 * validation de toute la suite */
		} else if (TclTypeValidate(NULL, ot, content, -1, &var)
			!= TCL_OK) {
		    return TCL_CONTINUE;
		}
	    }
	    if (ot != NULL && TclSumTagged(ot)) {
		/* v16w : "some charge" ou "none" */
		Tcl_Obj *pl = NULL;

		var = TclSumDecode(ot, content, &pl);
		content = pl;
	    }
	    if (ot == NULL || ot->kind != TCLT_SUM || var < 0
		    || var >= (int) ot->nfields) {
		return TCL_CONTINUE;
	    }
	    if (strcmp(Tcl_GetString(ot->fields[var].name != NULL
		    ? ot->fields[var].name : ot->fields[var].literal), "none")
		    == 0) {
		Tcl_WideInt w;
		Tcl_Obj *nt = Tcl_NewStringObj(BinLinkNull(tp), -1);

		Tcl_IncrRefCount(nt);
		rc = Tcl_GetWideIntFromObj(NULL, nt, &w);
		Tcl_DecrRefCount(nt);
		if (rc != TCL_OK) {
		    return TCL_CONTINUE;
		}
		zero = Tcl_NewWideIntObj(w);
		Tcl_IncrRefCount(zero);
		rc = BinFastEnc(c, lk->repr, zero, NULL, NULL, 0, depth + 1);
		Tcl_DecrRefCount(zero);
		return rc;
	    }
	    if (ot->fields[var].name == NULL || content == NULL
		    || strcmp(Tcl_GetString(ot->fields[var].name), "some")
		    != 0) {
		return TCL_CONTINUE;
	    }
	    payload = content;
	    target = some;
	}
	if (!BinOriginPos(lk->origin, c->starts, c->nstarts,
		c->wbase + out->len, 0, &origin)) {
	    return TCL_CONTINUE;
	}
	if (c->npend == c->maxpend) {
	    c->maxpend = c->maxpend ? 2 * c->maxpend : 8;
	    c->pend = (BinPend *) Tcl_Realloc(c->pend,
		    c->maxpend * sizeof(BinPend));
	}
	c->pend[c->npend].patch = out->len;
	c->pend[c->npend].origin = origin;
	c->pend[c->npend].repr = lk->repr;
	c->pend[c->npend].target = target;
	c->pend[c->npend].payload = payload;
	Tcl_IncrRefCount(payload);
	c->pend[c->npend].encl = NULL;
	c->pend[c->npend].scope = NULL;
	c->pend[c->npend].fin = 0;
	c->npend++;
	zero = Tcl_NewWideIntObj(0);
	Tcl_IncrRefCount(zero);
	rc = BinFastEnc(c, lk->repr, zero, NULL, NULL, 0, depth + 1);
	Tcl_DecrRefCount(zero);
	return rc;
    }
    if (tp->binAt != NULL) {
	/* at(EXPR).T : encodé à part, posé à la position EXPR à la fin (le
	 * remplissage y est compté depuis le début de la partie, comme dans
	 * la couche Tcl) */
	Tcl_WideInt off;
	BinBuf sub = {NULL, 0, 0};
	int rc;

	if (tp->binAtBody == NULL || BinExprValue(tp->binAt, encl, vals, nvals,
		&off) != TCL_OK) {
	    return TCL_CONTINUE;
	}
	{
	    /* comme la couche Tcl : wbase = la position, pas de structure
	     * englobante, des liens à part (écrits dans la partie) */
	    size_t sw = c->wbase, *ss = c->starts;
	    int sn = c->nstarts, sm = c->maxstarts, pn = c->npend;
	    int pm = c->maxpend;
	    BinPend *pp = c->pend;

	    c->wbase = (size_t) off;
	    c->starts = NULL;
	    c->nstarts = c->maxstarts = 0;
	    c->pend = NULL;
	    c->npend = c->maxpend = 0;
	    c->out = &sub;
	    rc = BinFastEnc(c, tp->binAtBody, v, encl, vals, nvals, depth + 1);
	    if (rc == TCL_OK) {
		rc = BinFlushLinks(c);
	    }
	    BinPendFree(c, 0);
	    if (c->pend != NULL) {
		Tcl_Free(c->pend);
	    }
	    if (c->starts != NULL) {
		Tcl_Free(c->starts);
	    }
	    c->out = out;
	    c->wbase = sw;
	    c->starts = ss;
	    c->nstarts = sn;
	    c->maxstarts = sm;
	    c->pend = pp;
	    c->npend = pn;
	    c->maxpend = pm;
	}
	if (rc != TCL_OK) {
	    if (sub.p != NULL) {
		Tcl_Free(sub.p);
	    }
	    return rc;
	}
	if (c->nlate == c->maxlate) {
	    c->maxlate = c->maxlate ? 2 * c->maxlate : 8;
	    c->late = (BinLate *) Tcl_Realloc(c->late,
		    c->maxlate * sizeof(BinLate));
	}
	c->late[c->nlate].off = (size_t) off;
	c->late[c->nlate++].buf = sub;
	return TCL_OK;
    }
    if (tp->kind == TCLT_SUM && tp->binTag != NULL) {
	/* somme balisée : la balise (déjà écrite) choisit la variante, qui
	 * doit être celle de la valeur */
	int var = BinTagVariant(tp, encl, vals, nvals), own = -1;
	TclType *ot = NULL;

	if (var < 0 || tp->fields[var].type == NULL) {
	    return TCL_CONTINUE;		/* le message : couche Tcl */
	}
	if (TclAnnotInfo(orig, NULL, &ot, &own, NULL) == 1
		&& (ot != tp || own != var)) {
	    return TCL_CONTINUE;
	}
	return BinFastEnc(c, tp->fields[var].type, v, NULL, NULL, 0,
		depth + 1);
    }
    if (BinFastLit(tp) >= 0) {
	unsigned char *b = Tcl_GetBytesFromObj(NULL, v, &n);

	if (b == NULL) {
	    return TCL_CONTINUE;
	}
	BinBufPut(out, b, (size_t) n);
	return TCL_OK;
    }
    if (BinFastString(tp)) {
	if (tp->binKind == TCLBIN_BYTES) {
	    unsigned char *b = Tcl_GetBytesFromObj(NULL, v, &n);
	    int rc;

	    if (b == NULL) {
		return TCL_CONTINUE;
	    }
	    if (tp->binDyn != NULL) {
		/* string(raw,$len), string(raw,int(u,16)) : la taille d'abord */
		rc = BinDynWrite(c, tp->binDyn, n, encl, vals, nvals);
		if (rc != TCL_OK) {
		    return rc;
		}
		b = Tcl_GetBytesFromObj(NULL, v, &n);	/* v n'a pas changé */
	    }
	    BinBufPut(out, b, (size_t) n);	/* comme la couche Tcl */
	    return TCL_OK;
	} else {
	    Tcl_Encoding enc = Tcl_GetEncoding(NULL, tp->binEnc);
	    Tcl_DString ds;
	    Tcl_Size len;
	    const char *str = Tcl_GetStringFromObj(v, &len);
	    int rc;

	    if (enc == NULL) {
		return TCL_CONTINUE;
	    }
	    Tcl_DStringInit(&ds);
	    rc = Tcl_UtfToExternalDStringEx(NULL, enc, str, len,
		    TCL_ENCODING_PROFILE_STRICT, &ds, NULL);
	    Tcl_FreeEncoding(enc);
	    n = Tcl_DStringLength(&ds);
	    if (rc != TCL_OK || (tp->binKind == TCLBIN_STR
		    && tp->binDyn == NULL && n > tp->binSize)) {
		Tcl_DStringFree(&ds);
		return TCL_CONTINUE;
	    }
	    if (tp->binDyn != NULL) {
		/* string(utf-8,$len), string(utf-8,int(u,16,be)) : la taille
		 * en octets, puis le texte, sans remplissage */
		rc = BinDynWrite(c, tp->binDyn, n, encl, vals, nvals);
		if (rc == TCL_OK) {
		    BinBufPut(out, Tcl_DStringValue(&ds), (size_t) n);
		}
		Tcl_DStringFree(&ds);
		return rc;
	    }
	    BinBufPut(out, Tcl_DStringValue(&ds), (size_t) n);
	    Tcl_DStringFree(&ds);
	    BinBufPut(out, NULL, tp->binKind == TCLBIN_STR
		    ? (size_t) (tp->binSize - n)
		    : (size_t) BinNulWidth(tp->binEnc));
	    return TCL_OK;
	}
    }
    if (BinFastScalar(tp)) {
	unsigned char buf[8], tmp;
	int big = tp->binEnd == TCLBIN_BE
		|| (tp->binEnd == TCLBIN_AUTO && bigDefault);
	size_t sz = (size_t) tp->binSize, k;

	if (tp->binKind == TCLBIN_FLOAT) {
	    double d;

	    if (Tcl_GetDoubleFromObj(NULL, v, &d) != TCL_OK) {
		return TCL_CONTINUE;
	    }
	    if (sz == 4) {
		float f = (float) d;

		memcpy(buf, &f, 4);
	    } else {
		memcpy(buf, &d, 8);
	    }
	    if (big != hostBig) {
		for (k = 0; k < sz / 2; k++) {
		    tmp = buf[k];
		    buf[k] = buf[sz - 1 - k];
		    buf[sz - 1 - k] = tmp;
		}
	    }
	} else {
	    Tcl_WideInt w;
	    unsigned long long u;

	    if (Tcl_GetWideIntFromObj(NULL, v, &w) != TCL_OK) {
		return TCL_CONTINUE;	/* u64 > 2^63, texte... : la couche Tcl */
	    }
	    u = (unsigned long long) w;
	    for (k = 0; k < sz; k++) {	/* octet de poids faible d'abord */
		buf[big ? sz - 1 - k : k] = (unsigned char) (u >> (8 * k));
	    }
	}
	BinBufPut(out, buf, sz);
	return TCL_OK;
    }
    if (tp->kind == TCLT_LIST && tp->elem != NULL) {
	/* une liste en cases à la disposition binaire : copie des scalaires */
	const unsigned char *cells;
	size_t off[BIN_FLAT_MAX], stride;
	int size[BIN_FLAT_MAX], ns;
	Tcl_WideInt want;

	(void) want;
	if ((cells = TclCompactData(v, tp->elem, &n)) != NULL
		&& (ns = BinCellsMatch(c, tp->elem, &stride, off, size)) > 0
		&& (tp->binDyn == NULL || tp->binDyn->kind != TCLDYN_PREFIX
		    || (out->len + (size_t) tp->binDyn->pre->binSize)
			% BinAlignOf(c, tp->elem, depth + 1) == 0)) {
	    /* (après un préfixe, les cases doivent rester alignées) */
	    if (tp->binDyn != NULL) {
		int rc = BinDynWrite(c, tp->binDyn, n, encl, vals, nvals);

		if (rc != TCL_OK) {
		    return rc;
		}
	    } else if (n != tp->arity) {
		return TCL_CONTINUE;
	    }
	    {
		size_t at = out->len;

		BinBufPut(out, NULL, (size_t) n * stride);
		BinCopyCells(out->p + at, cells, n, stride, ns, off, size);
	    }
	    return TCL_OK;
	}
    }
    if (Tcl_ListObjGetElements(NULL, v, &n, &elv) != TCL_OK) {
	return TCL_CONTINUE;
    }
    if (tp->kind == TCLT_LIST) {
	if (tp->binDyn != NULL) {
	    /* list($n).T, list(int(u,8)).T : nombre vérifié, ou préfixe écrit */
	    int rc = BinDynWrite(c, tp->binDyn, n, encl, vals, nvals);

	    if (rc != TCL_OK) {
		return rc;
	    }
	} else if (n != tp->arity) {
	    return TCL_CONTINUE;
	}
	for (i = 0; i < n; i++) {
	    int rc = BinFastEnc(c, tp->elem, elv[i], NULL, NULL, 0, depth + 1);

	    if (rc != TCL_OK) {
		return rc;
	    }
	}
	return TCL_OK;
    }
    /* produit : les champs, dans l'ordre du type */
    if (n != tp->nfields) {
	return TCL_CONTINUE;
    }
    {
	int n0 = c->npend, ns0 = c->nstarts, k;

	for (i = 0; i < n; i++) {
	    const TclType *ft = tp->fields[i].type;
	    int rc;

	    if (ft->binLink != NULL && tp->fields[i].defval != NULL) {
		c->nstarts = ns0;
		return TCL_CONTINUE;	/* lien nul possible : couche Tcl */
	    }
	    BinBufPad(out, BinAlignOf(c, ft, depth + 1));
	    if (i == 0) {
		/* le début de la structure : son premier champ, aligné */
		BinStartPush(&c->starts, &c->nstarts, &c->maxstarts,
			c->wbase + out->len);
	    }
	    rc = BinFastEnc(c, ft, elv[i], tp, elv, i, depth + 1);
	    if (rc != TCL_OK) {
		c->nstarts = ns0;
		return rc;
	    }
	}
	c->nstarts = ns0;
	/* les cibles des liens voient TOUS les champs du produit */
	for (k = n0; k < c->npend; k++) {
	    if (!c->pend[k].fin) {
		c->pend[k].encl = tp;
		c->pend[k].scope = v;
		Tcl_IncrRefCount(v);
		c->pend[k].fin = 1;
	    }
	}
    }
    BinBufPad(out, BinAlignOf(c, tp, depth));
    return TCL_OK;
}

/* Les cibles des liens en attente, à la suite de la sortie (alignées), puis
 * leurs adresses reportées ; une cible peut en ajouter d'autres. */
static int
BinFlushLinks(BinCtx *c)
{
    int k, rc;

    for (k = 0; k < c->npend; k++) {
	BinPend it = c->pend[k];	/* copie : pend peut être agrandi */
	BinBuf *out = c->out, tmp = {NULL, 0, 0};
	Tcl_Obj **sv = NULL, *relObj;
	Tcl_Size sn = 0;
	size_t tpos, *ss = c->starts;
	int sns = c->nstarts, sms = c->maxstarts;
	Tcl_WideInt rel;

	BinBufPad(out, BinAlignOf(c, it.target, 1));
	tpos = c->wbase + out->len;
	if (it.scope != NULL && Tcl_ListObjGetElements(NULL, it.scope, &sn,
		&sv) != TCL_OK) {
	    return TCL_CONTINUE;
	}
	c->starts = NULL;		/* starts {} pour la cible */
	c->nstarts = c->maxstarts = 0;
	rc = BinFastEnc(c, it.target, it.payload, it.encl, sv,
		(it.encl != NULL) ? sn : 0, 1);
	if (c->starts != NULL) {
	    Tcl_Free(c->starts);
	}
	c->starts = ss;
	c->nstarts = sns;
	c->maxstarts = sms;
	if (rc != TCL_OK) {
	    return rc;
	}
	rel = (Tcl_WideInt) tpos - (Tcl_WideInt) it.origin;
	if (rel < 0 && it.repr->binKind == TCLBIN_UINT) {
	    return TCL_CONTINUE;	/* le message : couche Tcl */
	}
	relObj = Tcl_NewWideIntObj(rel);
	Tcl_IncrRefCount(relObj);
	c->out = &tmp;
	rc = BinFastEnc(c, it.repr, relObj, NULL, NULL, 0, 1);
	c->out = out;
	Tcl_DecrRefCount(relObj);
	if (rc == TCL_OK) {
	    memcpy(out->p + it.patch, tmp.p, tmp.len);
	}
	if (tmp.p != NULL) {
	    Tcl_Free(tmp.p);
	}
	if (rc != TCL_OK) {
	    return rc;
	}
    }
    return TCL_OK;
}

/* type binary encode TYPE VALUE ?-endian E? ?-align A? : TCL_OK (résultat
 * posé), TCL_ERROR, ou TCL_CONTINUE (la couche Tcl prend le relais). */
static int
BinEncodeFast(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    const char *flag = Tcl_GetVar2(interp, "tcl_typebinaryc", NULL,
	    TCL_GLOBAL_ONLY);
    TclType *tp, *vt = NULL;
    size_t cap = 1;
    int bigDefault = 0, hostBig, rc;
    union { unsigned short s; unsigned char c[2]; } probe;
    Tcl_Size i, len;
    const char *text;
    BinBuf out = {NULL, 0, 0};
    BinCtx ctx;

    if ((flag != NULL && strcmp(flag, "0") == 0) || objc < 2 || objc % 2) {
	return TCL_CONTINUE;
    }
    for (i = 2; i < objc; i += 2) {
	const char *o = Tcl_GetString(objv[i]), *a = Tcl_GetString(objv[i + 1]);

	if (strcmp(o, "-endian") == 0 && strcmp(a, "little") == 0) {
	    bigDefault = 0;
	} else if (strcmp(o, "-endian") == 0 && strcmp(a, "big") == 0) {
	    bigDefault = 1;
	} else if (strcmp(o, "-align") == 0 && strcmp(a, "packed") == 0) {
	    cap = 1;
	} else if (strcmp(o, "-align") == 0 && strcmp(a, "natural") == 0) {
	    cap = 8;
	} else if (strcmp(o, "-align") == 0) {
	    Tcl_WideInt w;

	    if (Tcl_GetWideIntFromObj(NULL, objv[i + 1], &w) != TCL_OK
		    || w < 1 || (w & (w - 1)) != 0) {
		return TCL_CONTINUE;
	    }
	    cap = (size_t) w;
	} else {
	    return TCL_CONTINUE;	/* -dedupe, option inconnue : couche Tcl */
	}
    }
    if (TclIsAnnotated(objv[0])) {
	return TCL_CONTINUE;
    }
    text = Tcl_GetStringFromObj(objv[0], &len);
    {
	Tcl_Obj *saved = Tcl_GetObjResult(interp);

	Tcl_IncrRefCount(saved);
	tp = TclTypeParse(interp, text, len);
	Tcl_SetObjResult(interp, saved);
	Tcl_DecrRefCount(saved);
    }
    /* la valeur doit être typée du type demandé, comme pour la couche Tcl
     * (qui lit ses champs par $x(champ)) */
    if (tp == NULL || TclAnnotInfo(objv[1], NULL, &vt, NULL, NULL) != 1
	    || !TclTypeSame(vt, tp) || BinFastAlign(tp, cap, 0) == 0) {
	return TCL_CONTINUE;
    }
    {
	const TclType *seen[64];
	int nseen = 0;

	if (!BinLinksCovered(tp, cap, seen, &nseen, 0)) {
	    return TCL_CONTINUE;
	}
    }
    probe.s = 1;
    hostBig = (probe.c[0] == 0);
    ctx.cap = cap;
    ctx.bigDefault = bigDefault;
    ctx.hostBig = hostBig;
    ctx.nmemo = 0;
    ctx.out = &out;
    ctx.late = NULL;
    ctx.nlate = ctx.maxlate = 0;
    ctx.wbase = 0;
    ctx.starts = NULL;
    ctx.nstarts = ctx.maxstarts = 0;
    ctx.pend = NULL;
    ctx.npend = ctx.maxpend = 0;
    rc = BinFastEnc(&ctx, tp, objv[1], NULL, NULL, 0, 0);
    if (rc == TCL_OK) {
	rc = BinFlushLinks(&ctx);
    }
    BinPendFree(&ctx, 0);
    if (ctx.pend != NULL) {
	Tcl_Free(ctx.pend);
    }
    if (ctx.starts != NULL) {
	Tcl_Free(ctx.starts);
    }
    for (i = 0; i < ctx.nlate; i++) {
	/* at(...) : comme la couche Tcl, dans l'ordre, des zéros jusqu'à la
	 * position si la sortie est plus courte, puis les octets par-dessus */
	BinLate *l = &ctx.late[i];

	if (rc == TCL_OK) {
	    if (l->off > out.len) {
		BinBufPut(&out, NULL, l->off - out.len);
	    }
	    if (l->off + l->buf.len > out.len) {
		BinBufPut(&out, NULL, l->off + l->buf.len - out.len);
	    }
	    if (l->buf.len > 0) {
		memcpy(out.p + l->off, l->buf.p, l->buf.len);
	    }
	}
	if (l->buf.p != NULL) {
	    Tcl_Free(l->buf.p);
	}
    }
    if (ctx.late != NULL) {
	Tcl_Free(ctx.late);
    }
    if (rc == TCL_OK) {
	Tcl_SetObjResult(interp, Tcl_NewByteArrayObj(out.p, (Tcl_Size) out.len));
    }
    if (out.p != NULL) {
	Tcl_Free(out.p);
    }
    return rc;
}


/* --------------------------------------------------------------------
 * Décodage en C, même domaine que l'encodage : dispositions fixes.
 *
 * La valeur rendue a la forme de celle de la couche Tcl (vérifiée par
 * comparaison des représentations internes) :
 *   - scalaires : entiers et doubles nus ;
 *   - liste : liste nue de ses éléments ;
 *   - produit : liste de ses champs, ANNOTÉE de son type, sauf quand il est
 *     lui-même la valeur d'un champ (le constructeur retire l'annotation
 *     d'un champ, set {T}V champ $v ...).
 * Le décodage n'a d'effet qu'en cas de succès (-consumed compris).
 * -------------------------------------------------------------------- */

typedef struct {
    BinCtx b;
    Tcl_Interp *interp;
    const unsigned char *p;
    size_t len, pos, base;
    int strict;
    const TclType *refT[BIN_MEMO];
    Tcl_Obj *refO[BIN_MEMO];
    int nref;
    int linkdepth;		/* -1 : Inf (seul cas couvert) */
    size_t *starts;		/* débuts des structures englobantes */
    int nstarts, maxstarts;
    size_t chain[512];		/* cibles en cours (cycles ; liste chaînée :
				 * au-delà, la couche Tcl) */
    int nchain;
} BinDec;

static Tcl_Obj *
BinDecRef(BinDec *d, const TclType *tp)
{
    int k;

    for (k = 0; k < d->nref; k++) {
	if (d->refT[k] == tp) {
	    return d->refO[k];
	}
    }
    if (d->nref < BIN_MEMO) {
	d->refT[d->nref] = tp;
	d->refO[d->nref] = TclTypeRefFor(d->interp, (TclType *) tp, -1);
	return d->refO[d->nref++];
    }
    return TclTypeRefFor(d->interp, (TclType *) tp, -1);
}

static int
BinDecPad(BinDec *d, size_t al)
{
    size_t rel = d->pos - d->base, n, k;

    if (al <= 1 || rel % al == 0) {
	return TCL_OK;
    }
    n = al - rel % al;
    if (d->pos + n > d->len) {
	return TCL_CONTINUE;
    }
    if (d->strict) {
	for (k = 0; k < n; k++) {
	    if (d->p[d->pos + k] != 0) {
		return TCL_CONTINUE;	/* le message : couche Tcl */
	    }
	}
    }
    d->pos += n;
    return TCL_OK;
}

static int BinFastDec(BinDec *d, const TclType *tp, int asField,
	Tcl_Obj **vals, const TclType *encl, Tcl_Size nvals, int depth,
	Tcl_Obj **resPtr);

/* Lecture : la taille ou le nombre (préfixe lu, ou expression sur les
 * champs déjà lus). TCL_OK ou TCL_CONTINUE. */
static int
BinDynRead(BinDec *d, const TclBinDyn *dyn, const TclType *encl,
	Tcl_Obj **vals, Tcl_Size nvals, Tcl_WideInt *wantPtr)
{
    if (dyn->kind == TCLDYN_PREFIX) {
	Tcl_Obj *o = NULL;
	int rc = BinFastDec(d, dyn->pre, 1, NULL, NULL, 0, 1, &o);

	if (rc != TCL_OK) {
	    return rc;
	}
	Tcl_IncrRefCount(o);
	rc = (Tcl_GetWideIntFromObj(NULL, o, wantPtr) == TCL_OK
		&& *wantPtr >= 0) ? TCL_OK : TCL_CONTINUE;	/* u64 > 2^63 */
	Tcl_DecrRefCount(o);
	return rc;
    }
    return BinDynExpr(dyn, encl, vals, nvals, wantPtr);
}

/* Lit l'adresse d'un lien ; *nullPtr si c'est la valeur nulle, sinon
 * *targetPtr = position absolue de la cible. */
static int
BinLinkRead(BinDec *d, const TclType *tp, int *nullPtr, size_t *targetPtr,
	int depth)
{
    const TclBinLink *lk = tp->binLink;
    const char *nt = BinLinkNull(tp);
    size_t here = d->pos, origin;
    Tcl_Obj *a = NULL;
    Tcl_WideInt off, nv;
    int rc;

    if (d->linkdepth >= 0) {
	return TCL_CONTINUE;		/* -linkdepth N : couche Tcl */
    }
    rc = BinFastDec(d, lk->repr, 1, NULL, NULL, 0, depth + 1, &a);
    if (rc != TCL_OK) {
	return rc;
    }
    Tcl_IncrRefCount(a);
    rc = Tcl_GetWideIntFromObj(NULL, a, &off);
    Tcl_DecrRefCount(a);
    if (rc != TCL_OK) {
	return TCL_CONTINUE;
    }
    *nullPtr = 0;
    if (nt != NULL) {
	Tcl_Obj *n = Tcl_NewStringObj(nt, -1);

	Tcl_IncrRefCount(n);
	rc = Tcl_GetWideIntFromObj(NULL, n, &nv);
	Tcl_DecrRefCount(n);
	if (rc != TCL_OK) {
	    return TCL_CONTINUE;
	}
	if (nv == off) {
	    *nullPtr = 1;
	    return TCL_OK;
	}
    }
    if (!BinOriginPos(lk->origin, d->starts, d->nstarts, here, d->base,
	    &origin)) {
	return TCL_CONTINUE;
    }
    if ((off < 0 && (size_t) (-off) > origin - d->base)
	    || (off > 0 && (size_t) off > d->len - origin)) {
	return TCL_CONTINUE;		/* avant les données, ou au-delà */
    }
    *targetPtr = (size_t) ((Tcl_WideInt) origin + off);
    return TCL_OK;
}

/* La valeur d'un lien : nul (opt : none) ou cible lue ; le curseur revient
 * où il était. */
static int
BinLinkValue(BinDec *d, const TclType *tp, int isNull, size_t target,
	int asField, Tcl_Obj **vals, const TclType *encl, Tcl_Size nvals,
	int depth, Tcl_Obj **resPtr)
{
    int someIdx = -1, noneIdx = -1, rc, k;
    const TclType *some = BinLinkSome(tp, &someIdx, &noneIdx), *t;
    size_t save = d->pos, *ss = d->starts;
    int sns = d->nstarts, sms = d->maxstarts;
    Tcl_Obj *v = NULL;

    if (isNull) {
	if (some == NULL) {
	    return TCL_CONTINUE;	/* champ à défaut : couche Tcl */
	}
	/* comme field : le constructeur de la couche Tcl garde le contenu nu
	 * d'une somme opt ; ailleurs, la valeur annotée de mkSum */
	{
	    /* v16w : la valeur nulle est "none" (une somme balisée) */
	    /* v17z : la valeur nue, le littéral "none" */
	    Tcl_Obj *nv = TclSumTagged(tp) ? TclSumMake(tp, noneIdx, NULL)
		    : (tp->fields[noneIdx].literal != NULL)
		    ? Tcl_DuplicateObj(tp->fields[noneIdx].literal)
		    : Tcl_NewObj();

	    *resPtr = asField ? nv : TclNewAnnotatedOwn(nv,
		    TclTypeRefFor(d->interp, (TclType *) tp, noneIdx));
	}
	return TCL_OK;
    }
    for (k = 0; k < d->nchain; k++) {
	if (d->chain[k] == target) {
	    return TCL_CONTINUE;	/* cycle : le message, couche Tcl */
	}
    }
    if (d->nchain >= 512) {
	return TCL_CONTINUE;
    }
    d->chain[d->nchain++] = target;
    t = (some != NULL) ? some : tp->binLink->target;
    d->pos = target;
    d->starts = NULL;			/* starts {} pour la cible */
    d->nstarts = d->maxstarts = 0;
    /* la profondeur des types repart de 1 : une liste chaînée n'est bornée
     * que par la chaîne */
    (void) depth;
    rc = BinFastDec(d, t, (some != NULL) ? 1 : asField, vals, encl, nvals,
	    1, &v);
    if (d->starts != NULL) {
	Tcl_Free(d->starts);
    }
    d->starts = ss;
    d->nstarts = sns;
    d->maxstarts = sms;
    d->pos = save;
    d->nchain--;
    if (rc != TCL_OK) {
	return rc;
    }
    if (some != NULL && TclSumTagged(tp)) {
	v = TclSumMake(tp, someIdx, v);	/* v16w : "some charge" */
    }
    *resPtr = (some != NULL && !asField) ? TclNewAnnotatedOwn(v,
	    TclTypeRefFor(d->interp, (TclType *) tp, someIdx)) : v;
    return TCL_OK;
}

/* asField : la valeur est celle d'un champ (produit rendu sans annotation) */
static int
BinFastDec(BinDec *d, const TclType *tp, int asField, Tcl_Obj **vals,
	const TclType *encl, Tcl_Size nvals, int depth, Tcl_Obj **resPtr)
{
    Tcl_Size i, n;
    Tcl_Obj **elv, *lst;
    int rc;

    if (depth > 32) {
	return TCL_CONTINUE;
    }
    if (tp->binLink != NULL) {
	/* un lien hors d'un produit (élément de liste, cible) : suivi tout
	 * de suite */
	size_t target = 0;
	int isNull = 0;

	rc = BinLinkRead(d, tp, &isNull, &target, depth);
	if (rc != TCL_OK) {
	    return rc;
	}
	return BinLinkValue(d, tp, isNull, target, asField, vals, encl, nvals,
		depth, resPtr);
    }
    if (tp->binAt != NULL) {
	/* at(EXPR).T : lu à la position EXPR (depuis le début de la valeur
	 * lue) ; le curseur séquentiel ne bouge pas */
	Tcl_WideInt off;
	size_t save = d->pos;

	if (tp->binAtBody == NULL || BinExprValue(tp->binAt, encl, vals, nvals,
		&off) != TCL_OK || (Tcl_WideUInt) off > d->len - d->base) {
	    return TCL_CONTINUE;
	}
	d->pos = d->base + (size_t) off;
	rc = BinFastDec(d, tp->binAtBody, asField, vals, encl, nvals,
		depth + 1, resPtr);
	d->pos = save;
	return rc;
    }
    if (tp->kind == TCLT_SUM && tp->binTag != NULL) {
	/* somme balisée : la balise (champ déjà lu) choisit la variante ; la
	 * valeur garde son annotation (la variante), même comme champ */
	int var = BinTagVariant(tp, encl, vals, nvals);
	Tcl_Obj *payload;

	if (var < 0 || tp->fields[var].type == NULL) {
	    return TCL_CONTINUE;		/* le message : couche Tcl */
	}
	rc = BinFastDec(d, tp->fields[var].type, 1, NULL, NULL, 0, depth + 1,
		&payload);
	if (rc != TCL_OK) {
	    return rc;
	}
	*resPtr = TclNewAnnotatedOwn(payload,
		TclTypeRefFor(d->interp, (TclType *) tp, var));
	return TCL_OK;
    }
    {
	Tcl_Size ll = BinFastLit(tp);

	if (ll >= 0) {
	    /* un des littéraux, octet pour octet ; sinon la couche Tcl (et
	     * son message) */
	    Tcl_Obj *got;

	    if (d->pos + (size_t) ll > d->len) {
		return TCL_CONTINUE;
	    }
	    got = Tcl_NewByteArrayObj(d->p + d->pos, ll);
	    Tcl_IncrRefCount(got);
	    for (i = 0; i < tp->nfields; i++) {
		if (strcmp(Tcl_GetString(got),
			Tcl_GetString(tp->fields[i].literal)) == 0) {
		    break;
		}
	    }
	    if (i == tp->nfields) {
		Tcl_DecrRefCount(got);
		return TCL_CONTINUE;
	    }
	    d->pos += (size_t) ll;
	    *resPtr = Tcl_NewStringObj(Tcl_GetString(got), -1);
	    Tcl_DecrRefCount(got);
	    return TCL_OK;
	}
    }
    if (BinFastString(tp)) {
	const unsigned char *q = d->p + d->pos;
	size_t take, adv;

	if (tp->binKind == TCLBIN_CSTRING) {
	    size_t w = (size_t) BinNulWidth(tp->binEnc), k;

	    for (k = 0; d->pos + k + w <= d->len; k += w) {
		if (q[k] == 0 && (w == 1 || q[k + 1] == 0)) {
		    break;
		}
	    }
	    if (d->pos + k + w > d->len) {
		return TCL_CONTINUE;		/* pas de zéro final */
	    }
	    take = k;
	    adv = k + w;
	} else if (tp->binDyn != NULL) {
	    /* string(raw,$len), string(utf-8,int(u,16,be)) */
	    Tcl_WideInt want;

	    rc = BinDynRead(d, tp->binDyn, encl, vals, nvals, &want);
	    if (rc != TCL_OK) {
		return rc;
	    }
	    q = d->p + d->pos;		/* après le préfixe */
	    if ((Tcl_WideUInt) want > (Tcl_WideUInt) (d->len - d->pos)) {
		return TCL_CONTINUE;	/* données tronquées : couche Tcl */
	    }
	    take = adv = (size_t) want;
	} else {
	    take = adv = (size_t) tp->binSize;
	    if (d->pos + take > d->len) {
		return TCL_CONTINUE;
	    }
	}
	if (tp->binKind == TCLBIN_BYTES) {
	    *resPtr = Tcl_NewByteArrayObj(q, (Tcl_Size) take);
	} else {
	    Tcl_Encoding enc = Tcl_GetEncoding(NULL, tp->binEnc);
	    Tcl_DString ds;
	    Tcl_Size len;
	    const char *str;
	    int erc;

	    if (enc == NULL) {
		return TCL_CONTINUE;
	    }
	    Tcl_DStringInit(&ds);
	    erc = Tcl_ExternalToUtfDStringEx(NULL, enc, (const char *) q,
		    (Tcl_Size) take, TCL_ENCODING_PROFILE_STRICT, &ds, NULL);
	    Tcl_FreeEncoding(enc);
	    if (erc != TCL_OK) {
		Tcl_DStringFree(&ds);
		return TCL_CONTINUE;
	    }
	    str = Tcl_DStringValue(&ds);
	    len = Tcl_DStringLength(&ds);
	    if (tp->binKind == TCLBIN_STR && tp->binDyn == NULL) {
		/* taille fixe : les zéros de fin sont du remplissage
		 * (string trimright \x00 ; U+0000 s'écrit C0 80) */
		while (len >= 2 && (unsigned char) str[len - 2] == 0xC0
			&& (unsigned char) str[len - 1] == 0x80) {
		    len -= 2;
		}
		while (len >= 1 && str[len - 1] == '\0') {
		    len--;
		}
	    }
	    *resPtr = Tcl_NewStringObj(str, len);
	    Tcl_DStringFree(&ds);
	}
	d->pos += adv;
	return TCL_OK;
    }
    if (BinFastScalar(tp)) {
	size_t sz = (size_t) tp->binSize, k;
	const unsigned char *q = d->p + d->pos;
	int big = tp->binEnd == TCLBIN_BE
		|| (tp->binEnd == TCLBIN_AUTO && d->b.bigDefault);
	unsigned char buf[8];

	if (d->pos + sz > d->len) {
	    return TCL_CONTINUE;
	}
	d->pos += sz;
	if (tp->binKind == TCLBIN_FLOAT) {
	    for (k = 0; k < sz; k++) {
		buf[k] = q[(big != d->b.hostBig) ? sz - 1 - k : k];
	    }
	    if (sz == 4) {
		float f;

		memcpy(&f, buf, 4);
		*resPtr = Tcl_NewDoubleObj((double) f);
	    } else {
		double x;

		memcpy(&x, buf, 8);
		*resPtr = Tcl_NewDoubleObj(x);
	    }
	} else {
	    unsigned long long u = 0;

	    for (k = 0; k < sz; k++) {
		u |= (unsigned long long) q[big ? sz - 1 - k : k] << (8 * k);
	    }
	    if (tp->binKind == TCLBIN_SINT) {
		if (sz < 8 && (u >> (8 * sz - 1)) & 1) {
		    u |= ~0ULL << (8 * sz);	/* extension du signe */
		}
		*resPtr = Tcl_NewWideIntObj((Tcl_WideInt) u);
	    } else if (sz == 8) {
		*resPtr = Tcl_NewWideUIntObj((Tcl_WideUInt) u);
	    } else {
		*resPtr = Tcl_NewWideIntObj((Tcl_WideInt) u);
	    }
	}
	return TCL_OK;
    }
    if (tp->kind == TCLT_LIST) {
	Tcl_WideInt want;

	if (tp->binDyn != NULL) {
	    rc = BinDynRead(d, tp->binDyn, encl, vals, nvals, &want);
	    if (rc != TCL_OK) {
		return rc;
	    }
	} else {
	    want = tp->arity;
	}
	if (want < 0 || (size_t) want > d->len - d->pos) {
	    return TCL_CONTINUE;	/* taille absurde : couche Tcl */
	}
	n = (Tcl_Size) want;
	if (!d->strict && tp->elem != NULL) {
	    /* liste qui serait en cases, à la disposition binaire : les
	     * scalaires sont copiés dans les cases, sans objet par élément */
	    size_t off[BIN_FLAT_MAX], stride;
	    int size[BIN_FLAT_MAX], ns;
	    unsigned char *cells;

	    /* déjà aligné (champ précédé de son remplissage) ; après un
	     * préfixe qui le désaligne : élément par élément, comme la
	     * couche Tcl */
	    if ((d->pos - d->base) % BinAlignOf(&d->b, tp->elem, depth + 1) == 0
		    && (ns = BinCellsMatch(&d->b, tp->elem, &stride, off,
			size)) > 0
		    && (size_t) n * stride <= d->len - d->pos
		    && (lst = TclCompactNew((TclType *) tp, n, &cells))
			!= NULL) {
		BinCopyCells(cells, d->p + d->pos, n, stride, ns, off, size);
		d->pos += (size_t) n * stride;
		*resPtr = lst;
		return TCL_OK;
	    }
	}
	lst = Tcl_NewListObj(n, NULL);
	for (i = 0; i < n; i++) {
	    Tcl_Obj *e;

	    rc = BinFastDec(d, tp->elem, 0, NULL, NULL, 0, depth + 1, &e);
	    if (rc != TCL_OK) {
		TclDiscard(lst);
		return rc;
	    }
	    Tcl_ListObjAppendElement(NULL, lst, e);
	}
	*resPtr = lst;
	return TCL_OK;
    }
    /* produit */
    n = tp->nfields;
    elv = (Tcl_Obj **) Tcl_Alloc((n ? n : 1) * sizeof(Tcl_Obj *));
    {
	/* liens : l'adresse à sa place, la cible APRÈS tous les champs (ses
	 * tailles peuvent citer des champs qui suivent), comme la couche Tcl */
	size_t *tgt = (size_t *) Tcl_Alloc((n ? n : 1) * sizeof(size_t));
	int ns0 = d->nstarts, nlinks = 0;

	for (i = 0; i < n; i++) {
	    const TclType *ft = tp->fields[i].type;

	    rc = BinDecPad(d, BinAlignOf(&d->b, ft, depth + 1));
	    if (rc == TCL_OK && i == 0) {
		BinStartPush(&d->starts, &d->nstarts, &d->maxstarts, d->pos);
	    }
	    if (rc == TCL_OK && ft->binLink != NULL) {
		int isNull = 0;

		tgt[i] = 0;
		rc = BinLinkRead(d, ft, &isNull, &tgt[i], depth + 1);
		if (rc == TCL_OK && isNull) {
		    rc = BinLinkValue(d, ft, 1, 0, 1, NULL, NULL, 0, depth + 1,
			    &elv[i]);
		    tgt[i] = (size_t) -1;	/* déjà lu (nul) */
		} else if (rc == TCL_OK) {
		    elv[i] = Tcl_NewObj();	/* "" en attendant, comme fv$i */
		    nlinks++;
		}
	    } else if (rc == TCL_OK) {
		tgt[i] = (size_t) -1;
		rc = BinFastDec(d, ft, 1, elv, tp, i, depth + 1, &elv[i]);
	    }
	    if (rc != TCL_OK) {
		Tcl_Size j;

		for (j = 0; j < i; j++) {
		    Tcl_DecrRefCount(elv[j]);	/* référence prise ci-dessous */
		}
		Tcl_Free(elv);
		Tcl_Free(tgt);
		d->nstarts = ns0;
		return rc;
	    }
	    Tcl_IncrRefCount(elv[i]);
	}
	d->nstarts = ns0;
	for (i = 0; nlinks > 0 && i < n; i++) {
	    Tcl_Obj *lv = NULL;

	    if (tgt[i] == (size_t) -1) {
		continue;
	    }
	    rc = BinLinkValue(d, tp->fields[i].type, 0, tgt[i], 1, elv, tp, n,
		    depth + 1, &lv);
	    if (rc != TCL_OK) {
		for (i = 0; i < n; i++) {
		    Tcl_DecrRefCount(elv[i]);
		}
		Tcl_Free(elv);
		Tcl_Free(tgt);
		return rc;
	    }
	    Tcl_IncrRefCount(lv);
	    Tcl_DecrRefCount(elv[i]);
	    elv[i] = lv;
	}
	Tcl_Free(tgt);
    }
    rc = BinDecPad(d, BinAlignOf(&d->b, tp, depth));
    if (rc != TCL_OK) {
	for (i = 0; i < n; i++) {
	    Tcl_DecrRefCount(elv[i]);
	}
	Tcl_Free(elv);
	return rc;
    }
    lst = Tcl_NewListObj(n, elv);
    for (i = 0; i < n; i++) {
	Tcl_DecrRefCount(elv[i]);
    }
    Tcl_Free(elv);
    *resPtr = asField ? lst : TclNewAnnotatedOwn(lst, BinDecRef(d, tp));
    return TCL_OK;
}

/* type binary decode TYPE DATA ?-offset N? ?-endian E? ?-align A?
 * ?-strictpad B? ?-linkdepth D? ?-consumed VAR? */
static int
BinDecodeFast(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    const char *flag = Tcl_GetVar2(interp, "tcl_typebinaryc", NULL,
	    TCL_GLOBAL_ONLY);
    TclType *tp;
    BinDec d;
    union { unsigned short s; unsigned char c[2]; } probe;
    Tcl_Size i, len;
    Tcl_WideInt off = 0;
    Tcl_Obj *consumed = NULL, *res = NULL;
    const char *text;
    unsigned char *bytes;
    int rc, linkdepth = -1;

    if ((flag != NULL && strcmp(flag, "0") == 0) || objc < 2 || objc % 2) {
	return TCL_CONTINUE;
    }
    memset(&d, 0, sizeof(d));
    d.b.cap = 1;
    linkdepth = -1;
    for (i = 2; i < objc; i += 2) {
	const char *o = Tcl_GetString(objv[i]), *a = Tcl_GetString(objv[i + 1]);
	Tcl_WideInt w;

	if (strcmp(o, "-endian") == 0 && strcmp(a, "little") == 0) {
	    d.b.bigDefault = 0;
	} else if (strcmp(o, "-endian") == 0 && strcmp(a, "big") == 0) {
	    d.b.bigDefault = 1;
	} else if (strcmp(o, "-align") == 0 && strcmp(a, "packed") == 0) {
	    d.b.cap = 1;
	} else if (strcmp(o, "-align") == 0 && strcmp(a, "natural") == 0) {
	    d.b.cap = 8;
	} else if (strcmp(o, "-align") == 0) {
	    if (Tcl_GetWideIntFromObj(NULL, objv[i + 1], &w) != TCL_OK
		    || w < 1 || (w & (w - 1)) != 0) {
		return TCL_CONTINUE;
	    }
	    d.b.cap = (size_t) w;
	} else if (strcmp(o, "-offset") == 0) {
	    if (Tcl_GetWideIntFromObj(NULL, objv[i + 1], &off) != TCL_OK
		    || off < 0) {
		return TCL_CONTINUE;
	    }
	} else if (strcmp(o, "-strictpad") == 0) {
	    if (Tcl_GetBooleanFromObj(NULL, objv[i + 1], &d.strict) != TCL_OK) {
		d.strict = 0;		/* string is true -strict : faux */
	    }
	} else if (strcmp(o, "-linkdepth") == 0) {
	    /* sans lien, la profondeur ne joue pas ; une valeur fausse donne
	     * son message par la couche Tcl ; une profondeur finie, avec un
	     * lien : la couche Tcl (BinLinkRead) */
	    if (strcmp(a, "Inf") != 0 && (Tcl_GetWideIntFromObj(NULL,
		    objv[i + 1], &w) != TCL_OK || w < 0)) {
		return TCL_CONTINUE;
	    }
	    linkdepth = (strcmp(a, "Inf") == 0) ? -1 : (int) (w > 1000000 ? 1000000 : w);
	} else if (strcmp(o, "-consumed") == 0) {
	    consumed = (a[0] != '\0') ? objv[i + 1] : NULL;
	} else {
	    return TCL_CONTINUE;
	}
    }
    if (TclIsAnnotated(objv[0])) {
	return TCL_CONTINUE;
    }
    text = Tcl_GetStringFromObj(objv[0], &i);
    {
	Tcl_Obj *saved = Tcl_GetObjResult(interp);

	Tcl_IncrRefCount(saved);
	tp = TclTypeParse(interp, text, i);
	Tcl_SetObjResult(interp, saved);
	Tcl_DecrRefCount(saved);
    }
    /* un résultat produit seulement : les autres passent par set {T}V */
    if (tp == NULL || tp->kind != TCLT_PRODUCT
	    || BinFastAlign(tp, d.b.cap, 0) == 0) {
	return TCL_CONTINUE;
    }
    {
	const TclType *seen[64];
	int nseen = 0;

	if (!BinLinksCovered(tp, d.b.cap, seen, &nseen, 0)) {
	    return TCL_CONTINUE;
	}
    }
    d.linkdepth = linkdepth;
    /*
     * Les octets seulement maintenant : convertir les données d'un type que
     * le codec C ne couvre pas les ferait changer de représentation à
     * chaque appel (tableau d'octets ici, chaîne dans la couche Tcl : tout
     * le fichier converti dans les deux sens).
     */
    bytes = Tcl_GetBytesFromObj(NULL, objv[1], &len);
    if (bytes == NULL || (Tcl_WideInt) len < off) {
	return TCL_CONTINUE;
    }
    probe.s = 1;
    d.b.hostBig = (probe.c[0] == 0);
    d.interp = interp;
    d.p = bytes;
    d.len = (size_t) len;
    d.pos = d.base = (size_t) off;
    rc = BinFastDec(&d, tp, 0, NULL, NULL, 0, 0, &res);
    if (d.starts != NULL) {
	Tcl_Free(d.starts);
    }
    if (rc != TCL_OK) {
	return rc;
    }
    if (consumed != NULL && Tcl_ObjSetVar2(interp, consumed, NULL,
	    Tcl_NewWideIntObj((Tcl_WideInt) d.pos), TCL_LEAVE_ERR_MSG) == NULL) {
	TclDiscard(res);
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

static int
TypeBinaryCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    TclType *tp;
    Tcl_Obj *r, *vis, *content = NULL, *raw = NULL;
    Tcl_Size len;
    const char *text;
    int kind;

    if (objc < 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "type");
	return TCL_ERROR;
    }

    /* Un verbe d'action (decode, encode, deref, space), sauf si c'est le nom
     * d'un type et qu'il n'y a pas d'autre argument. */
    if (!TclIsAnnotated(objv[2])) {
	int i;

	text = Tcl_GetStringFromObj(objv[2], &len);
	for (i = 0; binVerbs[i] != NULL; i++) {
	    if (strcmp(text, binVerbs[i]) == 0) {
		int isType = 0;

		if (objc == 3) {
		    Tcl_Obj *saved = Tcl_GetObjResult(interp);

		    Tcl_IncrRefCount(saved);
		    isType = (TclTypeParse(interp, text, len) != NULL);
		    Tcl_SetObjResult(interp, saved);
		    Tcl_DecrRefCount(saved);
		}
		if (!isType) {
		    if (strcmp(binVerbs[i], "encode") == 0) {
			int frc = BinEncodeFast(interp, objc - 3, objv + 3);

			if (frc != TCL_CONTINUE) {
			    return frc;
			}
		    }
		    if (strcmp(binVerbs[i], "decode") == 0) {
			int frc = BinDecodeFast(interp, objc - 3, objv + 3);

			if (frc != TCL_CONTINUE) {
			    return frc;
			}
		    }
		    return BinCallFb(interp, "::fb::filebinary", NULL,
			    objc - 3, objv + 3, binVerbs[i]);
		}
	    }
	}
    }

    /* Une interrogation : annotation locale sur l'argument de type. */
    kind = TclAnnotInfo(objv[2], &content, NULL, NULL, &raw);
    if (kind == 2 && raw != NULL) {
	const char *q = Tcl_GetString(raw);
	size_t ql = strlen(q);

	if (strcmp(q, "sizeof?") == 0) {
	    return BinCallFb(interp, "::fb::sizeof", content, objc - 3,
		    objv + 3, NULL);
	}
	if (strcmp(q, "is?") == 0) {
	    if (objc < 4) {
		Tcl_WrongNumArgs(interp, 2, objv, "{is?}type data ?options?");
		return TCL_ERROR;
	    }
	    return BinCallFb(interp, "::fb::isvalid", content, objc - 3,
		    objv + 3, NULL);
	}
	if (strcmp(q, "what?") != 0 && ql > 0 && q[ql - 1] == '?') {
	    ERR(interp, "BIN", "unknown question \"%s\": must be is?, sizeof? "
		    "or what?", q);
	    return TCL_ERROR;
	}
    }
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "type");
	return TCL_ERROR;
    }
    text = Tcl_GetStringFromObj(objv[2], &len);
    tp = TclTypeParse(interp, text, len);
    if (tp == NULL) {
	return TCL_ERROR;
    }
    vis = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(vis);
    if (BinRepr(interp, tp, 0, vis, &r) != TCL_OK) {
	Tcl_DecrRefCount(vis);
	return TCL_ERROR;
    }
    Tcl_DecrRefCount(vis);
    if (r == NULL) {
	ERR(interp, "BIN", "type \"%s\" has no binary representation (use "
		"int(u|s,n), double(n), string(enc,N|z), bitarray(n), a "
		"literal sum, list(N).T or a product of these)", tp->name);
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, r);
    return TCL_OK;
}


/*
 * Annotations locales d'un mot (options -nom, questions nom?, cibles nom!),
 * de la plus récente à la plus ancienne : *words reçoit une liste neuve
 * (refcount 0), *subject le mot sans elles (non possédé : objv, ou un objet
 * gardé par la liste *keep). Rend le nombre d'annotations.
 */
/*
 * v16m : le texte d'une annotation locale peut porter plusieurs options,
 * dans la syntaxe des notes : « , » sépare, « . » descend, « = » donne une
 * valeur, (…) regroupe, "…" cite (substitutions backslash). Chaque option est
 * rendue à plat, son chemin écrit en entier :
 *	{-compact,-strict}	-> -compact  -strict
 *	{-a.(b=1,c="x,y")}	-> -a.b=1  -a.c="x,y"
 * Un texte qui ne suit pas cette syntaxe reste une seule option.
 */
static int
OptToken(const char *s, Tcl_Size *ip, Tcl_Size n)
{
    Tcl_Size i = *ip;

    if (i < n && s[i] == '"') {
	for (i++; i < n && s[i] != '"'; i++) {
	    if (s[i] == '\\' && i + 1 < n) {
		i++;
	    }
	}
	if (i >= n) {
	    return 0;
	}
	*ip = i + 1;
	return 1;
    }
    while (i < n && strchr(",.()=\"", s[i]) == NULL) {
	i++;
    }
    if (i == *ip) {
	return 0;
    }
    *ip = i;
    return 1;
}

static int OptSeq(const char *s, Tcl_Size *ip, Tcl_Size n, Tcl_DString *pre,
	Tcl_Obj *out);

static int
OptItem(const char *s, Tcl_Size *ip, Tcl_Size n, Tcl_DString *pre,
	Tcl_Obj *out)
{
    Tcl_DString path;
    Tcl_Size st = *ip;
    int ok = 1;

    Tcl_DStringInit(&path);
    Tcl_DStringAppend(&path, Tcl_DStringValue(pre), Tcl_DStringLength(pre));
    if (!OptToken(s, ip, n)) {
	Tcl_DStringFree(&path);
	return 0;
    }
    Tcl_DStringAppend(&path, s + st, *ip - st);
    while (*ip < n && s[*ip] == '.') {
	(*ip)++;
	if (*ip < n && s[*ip] == '(') {
	    (*ip)++;
	    Tcl_DStringAppend(&path, ".", 1);
	    ok = OptSeq(s, ip, n, &path, out);
	    if (ok && (*ip >= n || s[*ip] != ')')) {
		ok = 0;
	    }
	    (*ip)++;
	    Tcl_DStringFree(&path);
	    return ok;
	}
	st = *ip;
	if (!OptToken(s, ip, n)) {
	    Tcl_DStringFree(&path);
	    return 0;
	}
	Tcl_DStringAppend(&path, ".", 1);
	Tcl_DStringAppend(&path, s + st, *ip - st);
    }
    if (*ip < n && s[*ip] == '=') {
	(*ip)++;
	st = *ip;
	if (!OptToken(s, ip, n)) {
	    Tcl_DStringFree(&path);
	    return 0;
	}
	Tcl_DStringAppend(&path, "=", 1);
	Tcl_DStringAppend(&path, s + st, *ip - st);
    }
    Tcl_ListObjAppendElement(NULL, out, Tcl_NewStringObj(
	    Tcl_DStringValue(&path), Tcl_DStringLength(&path)));
    Tcl_DStringFree(&path);
    return 1;
}

static int
OptSeq(const char *s, Tcl_Size *ip, Tcl_Size n, Tcl_DString *pre,
	Tcl_Obj *out)
{
    while (1) {
	if (!OptItem(s, ip, n, pre, out)) {
	    return 0;
	}
	if (*ip >= n || s[*ip] != ',') {
	    return 1;
	}
	(*ip)++;
    }
}

static void
SplitOptions(const char *text, Tcl_Obj *out)
{
    Tcl_Obj *items = Tcl_NewListObj(0, NULL);
    Tcl_DString pre;
    Tcl_Size i = 0, n = (Tcl_Size) strlen(text);

    Tcl_IncrRefCount(items);
    Tcl_DStringInit(&pre);
    if (OptSeq(text, &i, n, &pre, items) && i == n) {
	Tcl_Obj **ev;
	Tcl_Size ne, k;

	Tcl_ListObjGetElements(NULL, items, &ne, &ev);
	for (k = 0; k < ne; k++) {
	    Tcl_ListObjAppendElement(NULL, out, ev[k]);
	}
    } else {
	Tcl_ListObjAppendElement(NULL, out, Tcl_NewStringObj(text, -1));
    }
    Tcl_DStringFree(&pre);
    Tcl_DecrRefCount(items);
}

static Tcl_Size
LocalWords(Tcl_Obj *word, Tcl_Obj **words, Tcl_Obj **subject, TclObjVec *keep)
{
    Tcl_Obj *cur = word, *top = NULL, *rest;
    Tcl_Size n = 0;

    *words = Tcl_NewListObj(0, NULL);
    while ((rest = TclAnnotPopTop(cur, &top)) != NULL) {
	const char *t = Tcl_GetString(top);

	if (strpbrk(t, "-?!") == NULL) {
	    TclDiscard(rest);
	    break;			/* une note ou un type : pas à nous */
	}
	SplitOptions(t, *words);		/* {-a,-b} (v16m) */
	TclVecAdd(keep, rest);
	cur = rest;
	n++;
    }
    *subject = cur;
    Tcl_ListObjLength(NULL, *words, &n);
    return n;
}

/*
 * v16m : deux types peuvent-ils accepter une même valeur ? Réponse prudente :
 * 1 dans le doute (string, any, var, profondeur dépassée). Avec EIAS, un
 * scalaire est une liste d'un élément, la liste vide est un dict vide, et une
 * liste extensible accepte la liste vide.
 */
static const TclType *
OverlapBase(const TclType *t)
{
    while (t != NULL && t->under != NULL
	    && (t->kind == TCLT_INT || t->kind == TCLT_DOUBLE
		|| t->kind == TCLT_STRING)) {
	t = t->under;
    }
    return t;
}

static int
SumLiteralFits(const TclType *t, Tcl_Obj *lit)
{
    return TclTypeValidate(NULL, t, lit, -1, NULL) == TCL_OK;
}

static int
MayOverlap(const TclType *a, const TclType *b, int depth)
{
    Tcl_Size i;

    a = OverlapBase(a);
    b = OverlapBase(b);
    if (depth > 8 || a == NULL || b == NULL || a == b
	    || TclTypeIsAny(a) || TclTypeIsAny(b)) {
	return 1;
    }
    if (a->kind != TCLT_SUM && b->kind == TCLT_SUM) {
	const TclType *x = a;

	a = b;
	b = x;
    }
    if (a->kind == TCLT_SUM) {
	for (i = 0; i < a->nfields; i++) {
	    const TclTypeField *f = &a->fields[i];

	    if (f->type == NULL) {
		if (f->literal != NULL && SumLiteralFits(b, f->literal)) {
		    return 1;
		}
	    } else if (MayOverlap(f->type, b, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    }
    if (a->kind == TCLT_STRING || b->kind == TCLT_STRING
	    || a->kind == TCLT_VAR || b->kind == TCLT_VAR) {
	return 1;
    }
    /* Mettre le scalaire, puis le dict, en premier. */
    if ((b->kind == TCLT_INT || b->kind == TCLT_DOUBLE)
	    && a->kind != TCLT_INT && a->kind != TCLT_DOUBLE) {
	const TclType *x = a;

	a = b;
	b = x;
    }
    if (a->kind == TCLT_INT || a->kind == TCLT_DOUBLE) {
	switch (b->kind) {
	case TCLT_INT:
	case TCLT_DOUBLE:
	    return 1;
	case TCLT_LIST:
	    return (b->arity < 0 || b->arity == 1)
		    && MayOverlap(a, b->elem, depth + 1);
	case TCLT_PRODUCT:
	    return b->nfields == 1
		    && MayOverlap(a, b->fields[0].type, depth + 1);
	default:
	    return 0;			/* un dict a un nombre pair de mots */
	}
    }
    if (b->kind == TCLT_DICT && a->kind != TCLT_DICT) {
	const TclType *x = a;

	a = b;
	b = x;
    }
    if (a->kind == TCLT_DICT) {
	switch (b->kind) {
	case TCLT_DICT:
	    return 1;			/* le dict vide, au moins */
	case TCLT_LIST:
	    return b->arity < 0 || b->arity % 2 == 0;
	case TCLT_PRODUCT:
	    return b->nfields % 2 == 0;
	default:
	    return 1;
	}
    }
    if (a->kind == TCLT_PRODUCT && b->kind == TCLT_LIST) {
	const TclType *x = a;

	a = b;
	b = x;
    }
    if (a->kind == TCLT_LIST && b->kind == TCLT_LIST) {
	if (a->arity < 0 || b->arity < 0) {
	    if (a->arity <= 0 || b->arity <= 0) {
		return 1;		/* la liste vide */
	    }
	} else if (a->arity != b->arity) {
	    return 0;
	} else if (a->arity == 0) {
	    return 1;
	}
	return MayOverlap(a->elem, b->elem, depth + 1);
    }
    if (a->kind == TCLT_LIST && b->kind == TCLT_PRODUCT) {
	if (a->arity >= 0 && a->arity != b->nfields) {
	    return 0;
	}
	if (b->nfields == 0) {
	    return 1;
	}
	for (i = 0; i < b->nfields; i++) {
	    if (!MayOverlap(a->elem, b->fields[i].type, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    }
    if (a->kind == TCLT_PRODUCT && b->kind == TCLT_PRODUCT) {
	if (a->nfields != b->nfields) {
	    return 0;
	}
	for (i = 0; i < a->nfields; i++) {
	    if (!MayOverlap(a->fields[i].type, b->fields[i].type, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    }
    return 1;
}

/*
 * v17b : deux types dont les FORMES CANONIQUES ne se rencontrent jamais, même
 * si l'un accepte des écritures de l'autre : un entier canonique n'a que des
 * chiffres (16), un double canonique a toujours « . », « e » ou est Inf (2.0,
 * 1e+23) — Tcl_PrintDouble l'assure, et la normalisation à la construction
 * (v17a) fait que toute valeur rangée est canonique. Une union {int}i |
 * {double}d est donc disjointe sur ses valeurs ; une écriture non canonique
 * (0x10, que les deux acceptent) va à la plus stricte (int), puis prend sa
 * forme canonique (16).
 */
static int
CanonDisjoint(const TclType *a, const TclType *b)
{
    if (a == NULL || b == NULL) {
	return 0;
    }
    if (a->metaMask != 0 && b->metaMask != 0) {
	return (a->metaMask & b->metaMask) == 0;	/* v17e : méta-types */
    }
    if ((a->kind == TCLT_INT && a->bitWidth == 0 && b->kind == TCLT_DOUBLE)
	    || (b->kind == TCLT_INT && b->bitWidth == 0
		    && a->kind == TCLT_DOUBLE)) {
	return 1;
    }
    return 0;
}

static Tcl_Obj *SumOverlapsEx(const TclType *tp, int canonical);

/* Les paires de variantes de la somme tp qui peuvent accepter une même
 * valeur : {{a b} {a c} ...}, vide si la somme est disjointe. Pour une union
 * (v17b), jugé sur les formes canoniques. */
Tcl_Obj *
TclTypeSumOverlaps(const TclType *tp)
{
    return SumOverlapsEx(tp, tp->sumMode == TCLT_SUM_UNION);
}

static Tcl_Obj *
SumOverlapsEx(const TclType *tp, int canonical)
{
    Tcl_Obj *res = Tcl_NewListObj(0, NULL);
    Tcl_Size i, j;

    for (i = 0; i < tp->nfields; i++) {
	for (j = i + 1; j < tp->nfields; j++) {
	    const TclTypeField *a = &tp->fields[i], *b = &tp->fields[j];
	    int ov;

	    if (a->type == NULL && b->type == NULL) {
		ov = a->literal != NULL && b->literal != NULL
			&& strcmp(Tcl_GetString(a->literal),
				Tcl_GetString(b->literal)) == 0;
	    } else if (a->type == NULL) {
		ov = a->literal != NULL && SumLiteralFits(b->type, a->literal);
	    } else if (b->type == NULL) {
		ov = b->literal != NULL && SumLiteralFits(a->type, b->literal);
	    } else if (canonical && CanonDisjoint(a->type, b->type)) {
		ov = 0;
	    } else {
		ov = MayOverlap(a->type, b->type, 0);
	    }
	    if (ov) {
		Tcl_Obj *pair[2];

		/* une variante sans nom : son indice */
		pair[0] = a->name ? a->name : a->literal ? a->literal
			: Tcl_NewWideIntObj(i);
		pair[1] = b->name ? b->name : b->literal ? b->literal
			: Tcl_NewWideIntObj(j);
		Tcl_ListObjAppendElement(NULL, res, Tcl_NewListObj(2, pair));
	    }
	}
    }
    return res;
}

/*
 * v16o : la définition d'un type, dans la syntaxe de type def (ce que
 * « type def NOM » rend). Un type nommé s'écrit par son nom, sauf au premier
 * niveau ; un produit ou une somme anonymes s'écrivent en entier.
 */
static void DefText(const TclType *tp, int top, Tcl_DString *ds);
static Tcl_Obj *TypeTextObj(const TclType *tp, int top);
static int TypeCanonicCmd(Tcl_Interp *interp, Tcl_Size objc,
			    Tcl_Obj *const objv[]);	/* v17c */
static int TypeMetaCmd(Tcl_Interp *interp, Tcl_Size objc,
			    Tcl_Obj *const objv[]);	/* v17e */
static int TypeParseCmd(Tcl_Interp *interp, Tcl_Size objc,
			    Tcl_Obj *const objv[]);	/* v17c */
static int TypeCallCmd(Tcl_Interp *interp, Tcl_Size objc,
			    Tcl_Obj *const objv[]);
static Tcl_Obj *SigRecord(Tcl_Interp *interp, Proc *procPtr, int call,
			    Tcl_Obj *pairs);
static int TypeProcCmd(Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);		/* v16p */
static int CastWordUnfold(Tcl_Interp *interp, Tcl_Obj *word);	/* v16r */

static void
DefWord(const char *s, Tcl_DString *ds)
{
    const char *p;
    int plain = (*s != '\0');

    for (p = s; *p; p++) {
	if (!(isalnum(UCHAR(*p)) || *p == '_' || *p == '-' || *p == '.'
		|| (*p & 0x80))) {
	    plain = 0;
	    break;
	}
    }
    if (plain) {
	Tcl_DStringAppend(ds, s, -1);
	return;
    }
    Tcl_DStringAppend(ds, "\"", 1);
    for (p = s; *p; p++) {
	if (*p == '"' || *p == '\\' || *p == '$' || *p == '[') {
	    Tcl_DStringAppend(ds, "\\", 1);
	}
	Tcl_DStringAppend(ds, p, 1);
    }
    Tcl_DStringAppend(ds, "\"", 1);
}

static void
DefDefault(const TclTypeField *f, Tcl_DString *ds)
{
    if (f->defval != NULL) {
	Tcl_DStringAppend(ds, " ?= ", 4);
	DefWord(Tcl_GetString(f->defval), ds);
    } else if (f->defcmd != NULL) {
	Tcl_DStringAppend(ds, " ?= [", 5);
	Tcl_DStringAppend(ds, Tcl_GetString(f->defcmd), -1);
	Tcl_DStringAppend(ds, "]", 1);
    }
}

static void
DefField(const TclTypeField *f, Tcl_DString *ds)
{
    if (f->type == NULL) {
	Tcl_DStringAppend(ds, "\"", 1);
	if (f->literal != NULL) {
	    Tcl_DStringAppend(ds, Tcl_GetString(f->literal), -1);
	}
	Tcl_DStringAppend(ds, "\"", 1);
	return;
    }
    Tcl_DStringAppend(ds, "{", 1);
    DefText(f->type, 2, ds);		/* les accolades du champ suffisent */
    Tcl_DStringAppend(ds, "}", 1);
    if (f->name != NULL) {
	Tcl_DStringAppend(ds, Tcl_GetString(f->name), -1);
    }
    DefDefault(f, ds);
}

static void
DefText(const TclType *tp, int top, Tcl_DString *ds)
{
    Tcl_Size i;

    if (tp == NULL) {
	Tcl_DStringAppend(ds, "string", 6);
	return;
    }
    if (tp->metaMask != 0) {		/* any, bare, typed... (v17e) */
	Tcl_DStringAppend(ds, tp->name, TCL_AUTO_LENGTH);
	return;
    }
    if (tp->variantOf != NULL && !(top == 1 && tp->nominal)) {
	/* v18b : un type de variante s'écrit S/v (type def S/v : sa charge,
	 * voir TypeDefCmd) */
	Tcl_DStringAppend(ds, tp->name, -1);
	return;
    }
    if (tp->variantOf != NULL) {
	/* v18e : type def chaud temp/celsius : sa définition, temp/celsius
	 * (et la chaîne d'une charge restreinte) */
	const TclType *pl = tp->fields[tp->variantIdx].type;

	Tcl_DStringAppend(ds, tp->variantOf->name, -1);
	Tcl_DStringAppend(ds, "/", 1);
	TclTypeAppendMemberName(ds, MemberName(tp, tp->variantIdx));
	if (pl != NULL && pl->variantOf != NULL) {
	    Tcl_DStringAppend(ds, pl->name + strlen(pl->variantOf->name), -1);
	}
	return;
    }
    if (top != 1 && (tp->nominal || tp->reserved)) {
	Tcl_DStringAppend(ds, tp->name, -1);
	return;
    }
    switch (tp->kind) {
    case TCLT_INT:
    case TCLT_DOUBLE:
    case TCLT_STRING:
	if (tp->nominal && tp->under != NULL) {
	    DefText(tp->under, 0, ds);	/* type def mm double */
	} else {
	    Tcl_DStringAppend(ds, tp->name, -1);
	}
	return;
    case TCLT_VAR:
	Tcl_DStringAppend(ds, tp->varTyped ? "var(typed)" : "var", -1);
	if (tp->elem != NULL) {
	    Tcl_DStringAppend(ds, ".", 1);
	    DefText(tp->elem, 0, ds);
	}
	return;
    case TCLT_LIST:
	if (tp->binDyn != NULL) {
	    Tcl_DStringAppend(ds, tp->name, -1);
	    return;
	}
	Tcl_DStringAppend(ds, "list", 4);
	if (tp->arity >= 0) {
	    char buf[32];

	    snprintf(buf, sizeof(buf), "(%" TCL_SIZE_MODIFIER "d)",
		    tp->arity);
	    Tcl_DStringAppend(ds, buf, -1);
	} else if (tp->lenRange) {	/* v17g */
	    char buf[64];

	    if (tp->lenMax < 0) {
		snprintf(buf, sizeof(buf), "(%" TCL_SIZE_MODIFIER "d:Inf)",
			tp->lenMin);
	    } else {
		snprintf(buf, sizeof(buf), "(%" TCL_SIZE_MODIFIER "d:%"
			TCL_SIZE_MODIFIER "d)", tp->lenMin, tp->lenMax);
	    }
	    Tcl_DStringAppend(ds, buf, -1);
	}
	if (tp->elem != NULL) {
	    Tcl_DStringAppend(ds, ".", 1);
	    DefText(tp->elem, 0, ds);
	}
	return;
    case TCLT_DICT:
	Tcl_DStringAppend(ds, "dict", 4);
	if (tp->keyed) {
	    Tcl_DStringAppend(ds, "(", 1);
	    for (i = 0; i < tp->nkeys; i++) {
		if (i > 0) {
		    Tcl_DStringAppend(ds, ", ", 2);
		}
		Tcl_DStringAppend(ds, Tcl_GetString(tp->keys[i].name), -1);
		if (tp->keys[i].optional) {
		    Tcl_DStringAppend(ds, "?", 1);
		}
		if (tp->keys[i].defval != NULL) {
		    Tcl_DStringAppend(ds, "=", 1);
		    DefWord(Tcl_GetString(tp->keys[i].defval), ds);
		}
	    }
	    Tcl_DStringAppend(ds, ")", 1);
	}
	if (tp->elem != NULL) {
	    Tcl_DStringAppend(ds, ".", 1);
	    DefText(tp->elem, 0, ds);
	}
	return;
    case TCLT_PRODUCT:
    case TCLT_SUM:
	if (!top) {
	    /* anonyme hors d'un champ : entre accolades */
	    Tcl_DStringAppend(ds, "{", 1);
	}
	for (i = 0; i < tp->nfields; i++) {
	    if (i > 0) {
		Tcl_DStringAppend(ds, tp->kind == TCLT_SUM ? ", " : "; ", 2);
	    }
	    DefField(&tp->fields[i], ds);
	}
	if (!top) {
	    Tcl_DStringAppend(ds, "}", 1);
	}
	return;
    }
    Tcl_DStringAppend(ds, tp->name, -1);
}

/* type def NOM : la définition (NOM peut être S/v, une variante). */
static int
TypeDefShow(Tcl_Interp *interp, Tcl_Obj *nameObj)
{
    Tcl_Size len;
    const char *text = Tcl_GetStringFromObj(nameObj, &len);
    TclType *tp = NULL;
    Tcl_DString ds;

    tp = TclTypeParse(interp, text, len);
    if (tp == NULL) {
	return TCL_ERROR;
    }
    Tcl_DStringInit(&ds);
    if (tp->variantOf != NULL && !tp->nominal) {
	/* S/v : sa charge (P/f est déjà le type du champ) */
	if (tp->fields[tp->variantIdx].type == NULL) {
	    DefField(&tp->fields[tp->variantIdx], &ds);
	} else {
	    DefText(tp->fields[tp->variantIdx].type, 1, &ds);
	}
	Tcl_DStringResult(interp, &ds);
	return TCL_OK;
    }
    DefText(tp, 1, &ds);
    Tcl_DStringResult(interp, &ds);
    return TCL_OK;
}

/* v16o : dans le message d'erreur de l'interpréteur, le nom canonique d'un
 * type anonyme (prod<cible:string;…>) remplacé par un nom lisible (S.v). */
void
TclTypeResultRename(Tcl_Interp *interp, const char *from, const char *to)
{
    Tcl_Obj *old, *r;
    const char *src, *p;
    Tcl_Size fl;

    if (interp == NULL || from == NULL || from[0] == '\0') {
	return;
    }
    old = Tcl_GetObjResult(interp);
    src = Tcl_GetString(old);
    if (strstr(src, from) == NULL) {
	return;
    }
    Tcl_IncrRefCount(old);
    fl = (Tcl_Size) strlen(from);
    r = Tcl_NewObj();
    while ((p = strstr(src, from)) != NULL) {
	Tcl_AppendToObj(r, src, p - src);
	Tcl_AppendToObj(r, to, -1);
	src = p + fl;
    }
    Tcl_AppendToObj(r, src, -1);
    Tcl_SetObjResult(interp, r);
    Tcl_DecrRefCount(old);
}

/*
 * v18g : type match T VALEUR : comment la valeur entre dans T.
 *   auto     : set {T}x $valeur l'accepte (même type, élargissement,
 *              valeur nue valide, prédicat tenu, variante de la somme) ;
 *   cast     : seul type cast T $valeur l'accepte (règle, famille,
 *              variante, troncature) ;
 *   mismatch : ni l'un ni l'autre.
 * Les deux essais sont les chemins réels (TclTypedConform, puis celui de
 * type cast) : la réponse ne peut pas contredire ce que feront set et
 * type cast. Un prédicat ou une règle sont donc évalués ; leur résultat
 * est jeté, la valeur n'est jamais modifiée.
 */
static int
TypeMatchCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    TclType *tp;
    Tcl_Obj *res, *pushed;
    Tcl_InterpState st;
    const char *tt, *word;
    Tcl_Size tl;
    int rc;

    if (objc != 4) {
	Tcl_WrongNumArgs(interp, 2, objv, "type value");
	return TCL_ERROR;
    }
    tt = Tcl_GetStringFromObj(objv[2], &tl);
    tp = TclTypeParse(interp, tt, tl);
    if (tp == NULL) {
	return TCL_ERROR;
    }
    st = Tcl_SaveInterpState(interp, TCL_OK);
    res = TclTypedConform(interp, tp, objv[3]);
    if (res != NULL) {
	Tcl_IncrRefCount(res);
	Tcl_DecrRefCount(res);
	word = "auto";
    } else {
	res = NULL;
	pushed = TclAnnotPush(objv[3], objv[2]);
	Tcl_IncrRefCount(pushed);
	rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &res);
	if (rc == TCL_OK && res != NULL) {
	    Tcl_SetObjResult(interp, res);	/* libéré par la restauration */
	}
	Tcl_DecrRefCount(pushed);
	word = (rc == TCL_OK) ? "cast" : "mismatch";
    }
    Tcl_RestoreInterpState(interp, st);
    Tcl_SetObjResult(interp, Tcl_NewStringObj(word, -1));
    return TCL_OK;
}

/* type is {question?}SUJET : une question sur un type ou une valeur. */
static int IsValueTest(Tcl_Interp *interp, Tcl_Obj *typeObj,
	Tcl_Obj *valueObj, int *resultPtr);

static int
TypeIsCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Tcl_Obj *words, *subject, *q;
    TclObjVec keep = {NULL, 0, 0};
    Tcl_Size n;
    int rc = TCL_ERROR;

    if (objc == 4) {
	/* v18f : type is T VALEUR, comme string is : la valeur est-elle de
	 * type T ? (une valeur typée : son type entre dans T ; nue : elle y
	 * serait valide) */
	int r = 0;

	if (IsValueTest(interp, objv[2], objv[3], &r) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(r));
	return TCL_OK;
    }
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "{question?}type|value, or type value");
	return TCL_ERROR;
    }
    n = LocalWords(objv[2], &words, &subject, &keep);
    Tcl_IncrRefCount(words);
    if (n != 1) {
	ERR(interp, "IS", "type is takes one question: type is {compact?}T "
		"or type is {compact?}$value");
	goto done;
    }
    Tcl_ListObjIndex(NULL, words, 0, &q);
    if (strcmp(Tcl_GetString(q), "compact?") == 0) {
	Tcl_Obj *content = NULL;
	TclType *tp = NULL;

	/*
	 * Une annotation locale sur une valeur ne garde que son contenu
	 * ({compact?}$P : le contenu V de P). Un contenu en cases : la valeur
	 * est compacte. Sinon, un nom de type : le type le demande-t-il
	 * (type def {-compact}T) ? Sinon une valeur ordinaire : 0.
	 */
	if (TclAnnotInfo(subject, &content, &tp, NULL, NULL) == 1) {
	    subject = content;
	}
	if (TclIsCompact(subject)) {
	    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(1));
	} else {
	    Tcl_Size tl;
	    const char *tt = Tcl_GetStringFromObj(subject, &tl);
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    tp = (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;
	    Tcl_RestoreInterpState(interp, st);
	    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(tp != NULL
		    && tp->compactWanted));
	}
	rc = TCL_OK;
    } else if (strcmp(Tcl_GetString(q), "sum?") == 0
	    || strcmp(Tcl_GetString(q), "enum?") == 0) {
	/* v17z : type is {sum?}X, {enum?}X : X un type, ou une valeur
	 * annotée (son type) ; une énumération n'a que des littéraux */
	TclType *tp = NULL;
	Tcl_Size i;
	int yes, st = 0, vv = -1;
	Tcl_Obj *cc = NULL;

	if (TclIsAnnotated(subject) && (TclAnnotResolve(NULL, subject, NULL,
		&st, &tp, &vv, &cc) != TCL_OK || st != TCLA_TYPED)) {
	    tp = NULL;
	}
	if (tp == NULL) {
	    Tcl_Size tl;
	    const char *tt = Tcl_GetStringFromObj(subject, &tl);

	    tp = ParseTypeOrVariant(interp, tt, tl);
	    if (tp == NULL) {
		goto done;
	    }
	}
	while (tp->kind != TCLT_SUM && tp->under != NULL) {
	    tp = tp->under;
	}
	yes = (tp->kind == TCLT_SUM);
	if (yes && Tcl_GetString(q)[0] == 'e') {
	    for (i = 0; i < tp->nfields && yes; i++) {
		yes = (tp->fields[i].type == NULL);
	    }
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(yes));
	rc = TCL_OK;
    } else if (strcmp(Tcl_GetString(q), "union?") == 0) {
	/* v16w : type is {union?}S : 1 si S est une union ("|"). */
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(subject, &tl);
	TclType *tp = (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;

	if (tp == NULL) {
	    goto done;
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(tp->kind == TCLT_SUM
		&& tp->sumMode == TCLT_SUM_UNION));
	rc = TCL_OK;
    } else if (strcmp(Tcl_GetString(q), "disjoint?") == 0) {
	/* v16m : type is {disjoint?}S : les paires de variantes de la somme
	 * S qui peuvent accepter une même valeur (vide : disjointe). */
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(subject, &tl);
	TclType *tp = (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;

	if (tp == NULL) {
	    goto done;
	}
	if (tp->kind != TCLT_SUM) {
	    ERR(interp, "IS", "type is {disjoint?}: %s is not a sum", tp->name);
	    goto done;
	}
	Tcl_SetObjResult(interp, TclTypeSumOverlaps(tp));
	rc = TCL_OK;
    } else {
	ERR(interp, "IS", "unknown question \"%s\": must be compact?, "
		"disjoint?, enum?, sum? or union?", Tcl_GetString(q));
    }
  done:
    Tcl_DecrRefCount(words);
    TclVecFree(&keep);
    return rc;
}


/*
 * type forget T ?T ...? : l'interpréteur oublie la définition de ces types.
 * Le nom est libre ensuite (un nouveau type def est permis). Les types ne
 * sont jamais libérés (d->all) : les valeurs et les variables déjà typées
 * gardent l'ancienne définition, un type distinct du nouveau de même nom.
 * Refus : un type intégré, un nom inconnu, un type dont se sert un autre
 * type nommé qui n'est pas oublié dans le même appel.
 */

/* Le nom k mentionne-t-il le type "name" (borné à gauche et à droite) ? */
static int
ForgetMentions(const char *k, const char *name)
{
    Tcl_Size len = (Tcl_Size) strlen(name);
    const char *p = k;

    while ((p = strstr(p, name)) != NULL) {
	if ((p == k || !TclTypeIsNameChar((unsigned char) p[-1]))
		&& !TclTypeIsNameChar((unsigned char) p[len])) {
	    return 1;
	}
	p++;
    }
    return 0;
}

/* tp atteint-il un des types de "doomed" (sans passer par un nom) ? */
static int
ForgetReaches(TclType *tp, TclType **doomed, Tcl_Size nd)
{
    Tcl_HashTable seen;
    TclType **stack = NULL;
    Tcl_Size top = 0, cap = 0, i;
    int found = 0, isNew;

#define FORGET_PUSH(t) do {						\
	TclType *t_ = (t);						\
	if (t_ != NULL) {						\
	    Tcl_CreateHashEntry(&seen, (char *) t_, &isNew);		\
	    if (isNew) {						\
		if (top == cap) {					\
		    cap = cap ? 2 * cap : 16;				\
		    stack = (TclType **) Tcl_Realloc(stack,		\
			    cap * sizeof(TclType *));			\
		}							\
		stack[top++] = t_;					\
	    }								\
	}								\
    } while (0)

    Tcl_InitHashTable(&seen, TCL_ONE_WORD_KEYS);
    FORGET_PUSH(tp);
    while (top > 0 && !found) {
	TclType *t = stack[--top];

	for (i = 0; i < nd; i++) {
	    if (t == doomed[i] && t != tp) {
		found = 1;
	    }
	}
	FORGET_PUSH(t->under);
	FORGET_PUSH(t->key);
	FORGET_PUSH(t->elem);
	FORGET_PUSH(t->binAtBody);
	FORGET_PUSH(t->binBase);
	if (t->binLink != NULL) {
	    FORGET_PUSH(t->binLink->repr);
	    FORGET_PUSH(t->binLink->target);
	}
	if (t->binDyn != NULL) {
	    FORGET_PUSH(t->binDyn->pre);
	}
	for (i = 0; i < t->nfields; i++) {
	    FORGET_PUSH(t->fields[i].type);
	}
    }
#undef FORGET_PUSH
    Tcl_Free(stack);
    Tcl_DeleteHashTable(&seen);
    return found;
}

/* Supprime de la table "tab" (clés chaîne) les entrées dont la clé mentionne
 * un des noms : un segment entre \1 (instances, conversions), ou un nom
 * n'importe où dans la clé (canon). ownsObj : la valeur est un Tcl_Obj compté. */
enum { FORGET_ANY, FORGET_SEGMENTS };

static void
ForgetKeys(Tcl_HashTable *tab, Tcl_Obj *const names[], Tcl_Size n, int how,
	int ownsObj)
{
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;
    char **doomed = NULL;
    Tcl_Size nk = 0, capk = 0, i, j;

    for (hPtr = Tcl_FirstHashEntry(tab, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	const char *k = (const char *) Tcl_GetHashKey(tab, hPtr);
	int hit = 0;

	for (j = 0; j < n && !hit; j++) {
	    const char *nm = Tcl_GetString(names[j]);

	    if (how == FORGET_ANY) {
		hit = ForgetMentions(k, nm);
	    } else {
		/* segments séparés par \1 : l'un d'eux est le nom */
		const char *p = k;

		while (!hit) {
		    const char *e = strchr(p, '\1');
		    Tcl_Size l = e ? (Tcl_Size) (e - p) : (Tcl_Size) strlen(p);

		    hit = (l == (Tcl_Size) strlen(nm)
			    && strncmp(p, nm, (size_t) l) == 0);
		    if (e == NULL) {
			break;
		    }
		    p = e + 1;
		}
	    }
	}
	if (hit) {
	    if (nk == capk) {
		capk = capk ? 2 * capk : 8;
		doomed = (char **) Tcl_Realloc(doomed, capk * sizeof(char *));
	    }
	    doomed[nk++] = DupStr(k, (Tcl_Size) strlen(k));
	}
    }
    for (i = 0; i < nk; i++) {
	hPtr = Tcl_FindHashEntry(tab, doomed[i]);
	if (hPtr != NULL) {
	    if (ownsObj) {
		/* converts : la lambda est comptée */
		Tcl_DecrRefCount((Tcl_Obj *) Tcl_GetHashValue(hPtr));
	    }
	    Tcl_DeleteHashEntry(hPtr);
	}
	Tcl_Free(doomed[i]);
    }
    Tcl_Free(doomed);
}

static int
TypeForgetCmd(Tcl_Interp *interp, TypeData *d, Tcl_Size n,
	Tcl_Obj *const names[])
{
    TclType **doomed;
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;
    Tcl_Size i, j;

    doomed = (TclType **) Tcl_Alloc((n > 0 ? n : 1) * sizeof(TclType *));
    for (i = 0; i < n; i++) {
	const char *nm = Tcl_GetString(names[i]);

	doomed[i] = NULL;
	hPtr = Tcl_FindHashEntry(&d->names, nm);
	if (hPtr != NULL) {
	    TclType *tp = (TclType *) Tcl_GetHashValue(hPtr);

	    if (tp == NULL || tp->reserved || TclTypeIsAny(tp)
		    || tp == d->tInt || tp == d->tDouble || tp == d->tString
		    || tp == d->tList || tp == d->tDict || tp == d->tVar) {
		ERR(interp, "NAME", "type \"%s\" is built in: it cannot be "
			"forgotten", nm);
		Tcl_Free(doomed);
		return TCL_ERROR;
	    }
	    doomed[i] = tp;
	} else if (Tcl_FindHashEntry(&d->generics, nm) == NULL) {
	    ERR(interp, "UNKNOWN", "type \"%s\" is not defined", nm);
	    Tcl_Free(doomed);
	    return TCL_ERROR;
	}
    }

    /*
     * Un autre type nommé, qui reste, se sert-il d'un type oublié ? Un alias
     * (même TclType sous un autre nom) n'est pas un usage : il garde le type.
     */
    for (hPtr = Tcl_FirstHashEntry(&d->names, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	const char *k = (const char *) Tcl_GetHashKey(&d->names, hPtr);
	TclType *tp = (TclType *) Tcl_GetHashValue(hPtr);
	int listed = 0;

	if (tp == NULL || tp->reserved) {
	    continue;
	}
	for (j = 0; j < n; j++) {
	    if (strcmp(k, Tcl_GetString(names[j])) == 0 || tp == doomed[j]) {
		listed = 1;
	    }
	}
	if (!listed && ForgetReaches(tp, doomed, n)) {
	    for (j = 0; j < n; j++) {
		if (doomed[j] != NULL && ForgetReaches(tp, doomed + j, 1)) {
		    break;
		}
	    }
	    ERR(interp, "INUSE", "type \"%s\" is used by type \"%s\": forget "
		    "both (type forget %s %s)",
		    j < n ? Tcl_GetString(names[j]) : "?", k, k,
		    j < n ? Tcl_GetString(names[j]) : "?");
	    Tcl_Free(doomed);
	    return TCL_ERROR;
	}
    }

    for (i = 0; i < n; i++) {
	const char *nm = Tcl_GetString(names[i]);

	hPtr = Tcl_FindHashEntry(&d->names, nm);
	if (hPtr != NULL) {
	    Tcl_DeleteHashEntry(hPtr);
	}
	hPtr = Tcl_FindHashEntry(&d->generics, nm);
	if (hPtr != NULL) {
	    /*
	     * La famille reste utilisée par ses instances (->family) : elle
	     * est rangée sous une clé qui ne peut pas être un nom (\1), et
	     * libérée avec les autres par TclTypesFreeGenerics.
	     */
	    void *gen = Tcl_GetHashValue(hPtr);
	    char key[64];
	    int isNew;

	    snprintf(key, sizeof(key), "\1forgotten\1%p", gen);
	    Tcl_DeleteHashEntry(hPtr);
	    Tcl_SetHashValue(Tcl_CreateHashEntry(&d->generics, key, &isNew),
		    gen);
	}
    }
    ForgetKeys(&d->instances, names, n, FORGET_SEGMENTS, 0);
    ForgetKeys(&d->converts, names, n, FORGET_SEGMENTS, 1);
    ForgetKeys(&d->canon, names, n, FORGET_ANY, 0);
    Tcl_Free(doomed);
    TclTypesBump(d);
    return TCL_OK;
}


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

typedef struct MNum {
    int isD;			/* 1 : d ; 0 : w ; < 0 : à lire ailleurs */
    union {
	Tcl_WideInt w;
	double d;
    };
} MNum;

/* type map : petits entiers partagés dans un résultat en objets */
#define MAP_SMALL_LO (-256)
#define MAP_SMALL_HI 1023

enum {
    MN_CONST, MN_VAR, MN_NEG, MN_POS, MN_NOT, MN_ADD, MN_SUB, MN_MUL, MN_DIV,
    MN_MOD, MN_POW, MN_LT, MN_LE, MN_GT, MN_GE, MN_EQ, MN_NE, MN_AND, MN_OR,
    MN_COND, MN_FUNC,
    MN_ASSIGN, MN_SEQ		/* v18l : v = E (slot, a), a ; b (corps) */
};

enum {
    MF_ABS, MF_SQRT, MF_SIN, MF_COS, MF_TAN, MF_ASIN, MF_ACOS, MF_ATAN,
    MF_SINH, MF_COSH, MF_TANH, MF_EXP, MF_LOG, MF_LOG10, MF_FLOOR, MF_CEIL,
    MF_ROUND, MF_INT, MF_DOUBLE, MF_POWF, MF_ATAN2, MF_FMOD, MF_HYPOT,
    MF_MIN, MF_MAX,
    MF_INCR			/* v18l : vecIncr(v, n), l'incr d'un corps */
};

static const struct {
    const char *name;
    int fn, minArgs, maxArgs;
} mapFuncs[] = {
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

typedef struct MNode {
    int kind, a, b, c;		/* opérandes (rangs de noeuds) */
    int slot;			/* MN_VAR : rang de la variable */
    int fn, nargs, args[8];	/* MN_FUNC */
    MNum k;			/* MN_CONST */
} MNode;

typedef struct MProg {
    MNode *n;
    int nn, cap;
    Tcl_Obj **names;		/* les variables lues, dans l'ordre */
    int nnames, capNames;
    int bad;			/* hors du sous-ensemble */
    Tcl_Obj *badText;		/* v18n : la première partie hors du
				 * sous-ensemble, sous forme canonique (pour
				 * type map -report) ; NULL : opérations
				 * typées éteintes */
    Tcl_Obj *rawConst;		/* v18n : la première constante dont
				 * l'écriture n'est pas celle d'un résultat
				 * (0x1F, 1e3), ou NULL */
} MProg;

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

static int MParse(MProg *g, const char *text, int stmts);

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

static int
MIdent(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
	    || (c >= '0' && c <= '9') || c == '_';
}

/*
 * v18n (4 décembre) : l'expression est lue par l'analyseur d'expr lui-même
 * (Tcl_ParseExpr), mise sous forme d'arbre canonique (CEParseTok, comme le
 * graphe de forme de la ligne droite), puis traduite noeud par noeud. Les
 * priorités, les blancs, les parenthèses sont donc ceux d'expr, sans
 * seconde lecture. Le sous-ensemble est inchangé : nombres (entier ou
 * flottant), variables simples ${x}, opérateurs arithmétiques et de
 * comparaison, && || ! ?:, fonctions de mapFuncs ; avec stmts, x = E et ;.
 * En plus : le raccourci [( E )], lu comme E.
 */

static Tcl_Obj *CEParseTok(Tcl_Interp *interp, Tcl_Token *t, int bare,
	int depth);
static int MCanonText(Tcl_Obj *o);
static int MFresh(const MProg *g, int i);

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

static int MFromTree(MProg *g, Tcl_Obj *t, int stmts, int depth);

/* le texte d'une expression : son arbre, traduit */
static int
MFromText(MProg *g, const char *text, Tcl_Size len, int stmts, int depth)
{
    Tcl_Parse parse;
    Tcl_Obj *t = NULL;
    int r;

    if (len < 0) {
	len = (Tcl_Size) strlen(text);
    }
    if (depth > 200) {
	return MBadTree(g, Tcl_NewStringObj(text, len));
    }
    if (Tcl_ParseExpr(NULL, text, len, &parse) != TCL_OK) {
	return MBadTree(g, Tcl_NewStringObj(text, len));
    }
    if (parse.numTokens > 0) {
	t = CEParseTok(NULL, parse.tokenPtr, 0, 0);
    }
    Tcl_FreeParse(&parse);
    if (t == NULL) {
	return MBadTree(g, Tcl_NewStringObj(text, len));
    }
    Tcl_IncrRefCount(t);
    r = MFromTree(g, t, stmts, depth + 1);
    Tcl_DecrRefCount(t);
    return g->bad ? -1 : r;
}

/* la lecture d'un programme (stmts : un corps, x = E et ;) ; -1 et g->bad
 * hors du sous-ensemble */
static int
MParse(MProg *g, const char *text, int stmts)
{
    return MFromText(g, text, -1, stmts, 0);
}

/* un nom simple (celui d'une variable lue ou affectée) */
static int
MName(const char *s, Tcl_Size len)
{
    Tcl_Size k;

    if (len == 0) {
	return 0;
    }
    for (k = 0; k < len; k++) {
	if (!MIdent(s[k])) {
	    return 0;
	}
    }
    return 1;
}

static int
MFromTree(MProg *g, Tcl_Obj *t, int stmts, int depth)
{
    Tcl_Obj **ev;
    Tcl_Size n, tl, ol;
    const char *tx, *op;
    int r, kind;

    if (g->bad) {
	return -1;
    }
    if (depth > 400 || Tcl_ListObjGetElements(NULL, t, &n, &ev) != TCL_OK
	    || n == 0) {
	return MBadTree(g, t);
    }
    if (n == 1) {
	/* une feuille : son texte canonique */
	tx = Tcl_GetStringFromObj(t, &tl);
	while (tl > 0 && isspace(UCHAR(*tx))) {
	    tx++;
	    tl--;
	}
	while (tl > 0 && isspace(UCHAR(tx[tl - 1]))) {
	    tl--;
	}
	if (tl > 3 && tx[0] == '$' && tx[1] == '{' && tx[tl - 1] == '}') {
	    /* ${x} (pas ${a(i)}, ${::x} : expr) */
	    if (!MName(tx + 2, tl - 3)) {
		return MBadTree(g, t);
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
		if (g->rawConst == NULL && !MCanonText(o)) {
		    g->rawConst = Tcl_NewStringObj(tx, tl);
		    Tcl_IncrRefCount(g->rawConst);
		}
	    }
	    Tcl_DecrRefCount(o);
	    return (r < 0) ? MBadTree(g, t) : r;
	}
	return MBadTree(g, t);		/* {texte}, "[f ...]", ${a(i)}... */
    }
    if (n != 3) {
	return MBadTree(g, t);
    }
    op = Tcl_GetStringFromObj(ev[1], &ol);
    if (Tcl_GetCharLength(ev[0]) == 0) {
	/* {} op X : un unaire, ou une fonction et ses arguments */
	if (ol == 1 && (op[0] == '-' || op[0] == '+' || op[0] == '!')) {
	    int a = MFromTree(g, ev[2], stmts, depth + 1);

	    if (a < 0) {
		return -1;
	    }
	    r = MNew(g, (op[0] == '-') ? MN_NEG : (op[0] == '+') ? MN_POS
		    : MN_NOT);
	    g->n[r].a = a;
	    return r;
	}
	{
	    Tcl_Obj *args[9], *c = ev[2];
	    int k, na = 0, fn, av[8];

	    for (k = 0; mapFuncs[k].name; k++) {
		if ((Tcl_Size) strlen(mapFuncs[k].name) == ol
			&& memcmp(mapFuncs[k].name, op, (size_t) ol) == 0) {
		    break;
		}
	    }
	    if (mapFuncs[k].name == NULL) {
		return MBadTree(g, t);	/* ~, (), une autre fonction */
	    }
	    fn = k;
	    /* les arguments : une chaîne de « , » à gauche */
	    if (Tcl_GetCharLength(c) > 0) {
		for (;;) {
		    Tcl_Obj **cv;
		    Tcl_Size cn, cl;
		    const char *co = NULL;

		    if (na == 9 || Tcl_ListObjGetElements(NULL, c, &cn, &cv)
			    != TCL_OK) {
			return MBadTree(g, t);
		    }
		    if (cn == 3) {
			co = Tcl_GetStringFromObj(cv[1], &cl);
			if (cl != 1 || co[0] != ',') {
			    co = NULL;
			}
		    }
		    if (co != NULL) {
			args[na++] = cv[2];
			c = cv[0];
			continue;
		    }
		    args[na++] = c;
		    break;
		}
	    }
	    if (na < mapFuncs[fn].minArgs || na > mapFuncs[fn].maxArgs
		    || na > 8) {
		return MBadTree(g, t);
	    }
	    for (k = 0; k < na; k++) {	/* (dans l'ordre écrit) */
		if ((av[k] = MFromTree(g, args[na - 1 - k], stmts,
			depth + 1)) < 0) {
		    return -1;
		}
	    }
	    r = MNew(g, MN_FUNC);
	    g->n[r].fn = mapFuncs[fn].fn;
	    g->n[r].nargs = na;
	    for (k = 0; k < na; k++) {
		g->n[r].args[k] = av[k];
	    }
	    return r;
	}
    }
    if (ol == 1 && op[0] == '?') {
	Tcl_Obj **bv;
	Tcl_Size bn, bl = 0;
	const char *bo = NULL;
	int c, a, b;

	if (Tcl_ListObjGetElements(NULL, ev[2], &bn, &bv) != TCL_OK
		|| bn != 3) {
	    return MBadTree(g, t);
	}
	bo = Tcl_GetStringFromObj(bv[1], &bl);
	if (bl != 1 || bo[0] != ':') {
	    return MBadTree(g, t);
	}
	if ((c = MFromTree(g, ev[0], stmts, depth + 1)) < 0
		|| (a = MFromTree(g, bv[0], stmts, depth + 1)) < 0
		|| (b = MFromTree(g, bv[2], stmts, depth + 1)) < 0) {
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
	int slot, a;

	tx = Tcl_GetStringFromObj(ev[0], &tl);
	if (!MName(tx, tl) || (tx[0] >= '0' && tx[0] <= '9')) {
	    return MBadTree(g, t);	/* (a, b) = ..., ${v} = ... */
	}
	slot = MSlot(g, tx, tl);
	if ((a = MFromTree(g, ev[2], stmts, depth + 1)) < 0) {
	    return -1;
	}
	r = MNew(g, MN_ASSIGN);
	g->n[r].slot = slot;
	g->n[r].a = a;
	return r;
    }
    if (stmts && ol == 1 && op[0] == ';') {
	int a, b;

	if ((a = MFromTree(g, ev[0], stmts, depth + 1)) < 0) {
	    return -1;
	}
	if (Tcl_GetCharLength(ev[2]) == 0) {
	    return a;			/* (un ; final) */
	}
	if ((b = MFromTree(g, ev[2], stmts, depth + 1)) < 0) {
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
	return MBadTree(g, t);		/* eq, in, &, <<, = hors corps... */
    }
#undef MOP
    {
	int a, b;

	if ((a = MFromTree(g, ev[0], stmts, depth + 1)) < 0
		|| (b = MFromTree(g, ev[2], stmts, depth + 1)) < 0) {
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
#define M_EXACT ((Tcl_WideInt) 1 << 53)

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

static int MEval(const MProg *g, int i, const MNum *vars, MNum *out);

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
	if (!MEval(g, nd->args[k], vars, &v[k])) {
	    return 0;
	}
    }
    return MFuncApply(nd->fn, nd->nargs, v, out);
}

/* v18m : une opération binaire sur ses opérandes calculés (MEval, et le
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

static int
MEval(const MProg *g, int i, const MNum *vars, MNum *out)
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
	if (!MEval(g, nd->a, vars, &a)) {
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
	return MEval(g, nd->a, vars, out);
    case MN_NOT:
	if (!MEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	out->isD = 0;
	out->w = !MTruth(a);
	return 1;
    case MN_AND:
    case MN_OR:
	if (!MEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	out->isD = 0;
	if (nd->kind == MN_AND ? !MTruth(a) : MTruth(a)) {
	    out->w = (nd->kind == MN_OR);
	    return 1;
	}
	if (!MEval(g, nd->b, vars, &b)) {
	    return 0;
	}
	out->w = MTruth(b);
	return 1;
    case MN_COND:
	if (!MEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	return MEval(g, MTruth(a) ? nd->b : nd->c, vars, out);
    case MN_FUNC:
	return MEvalFunc(g, nd, vars, out);
    case MN_ASSIGN:
	/* v18l : les variables d'un corps sont à nous (VecScriptLoop) */
	if (!MEval(g, nd->a, vars, out)) {
	    return 0;
	}
	((MNum *) vars)[nd->slot] = *out;
	return 1;
    case MN_SEQ:
	if (!MEval(g, nd->a, vars, &a)) {
	    return 0;
	}
	return MEval(g, nd->b, vars, out);
    default:
	break;
    }

    /* binaires */
    if (!MEval(g, nd->a, vars, &a) || !MEval(g, nd->b, vars, &b)) {
	return 0;
    }
    return MBinApply(nd->kind, a, b, out);
}

/*
 * v18m : le programme linéaire de la voie complexe. L'arbre du corps
 * (MEval, récursif, un noeud à la fois) traduit une fois en une suite
 * d'opérations sur une pile de nombres, avec des sauts pour ?:, && et ||.
 * Chaque opération applique exactement la règle de MEval (MBinApply,
 * MFuncApply) : même résultat, même refus. La pile est bornée (64).
 */
enum {
    ML_CONST, ML_VAR, ML_NEG, ML_NOT, ML_BIN, ML_FUNC, ML_ANDJ, ML_ORJ,
    ML_TRUTH, ML_JFALSE, ML_JMP, ML_STORE, ML_POP
};

typedef struct MLOp {
    int op, arg, n;		/* n : nombre d'arguments, ou cible d'un saut */
    MNum k;
} MLOp;

typedef struct MLProg {
    MLOp *ops;
    int nops, cap, depth, maxDepth, bad;
} MLProg;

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

static void
MLCompile(const MProg *g, int i, MLProg *p)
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
	MLCompile(g, nd->a, p);
	return;
    case MN_NEG:
	MLCompile(g, nd->a, p);
	MLEmit(p, ML_NEG, 0, 0, 0);
	return;
    case MN_NOT:
	MLCompile(g, nd->a, p);
	MLEmit(p, ML_NOT, 0, 0, 0);
	return;
    case MN_AND:
    case MN_OR:
	MLCompile(g, nd->a, p);
	j1 = MLEmit(p, nd->kind == MN_AND ? ML_ANDJ : ML_ORJ, 0, 0, -1);
	MLCompile(g, nd->b, p);
	MLEmit(p, ML_TRUTH, 0, 0, 0);
	p->ops[j1].n = p->nops;
	return;
    case MN_COND:
	MLCompile(g, nd->a, p);
	j1 = MLEmit(p, ML_JFALSE, 0, 0, -1);
	d0 = p->depth;
	MLCompile(g, nd->b, p);
	j2 = MLEmit(p, ML_JMP, 0, 0, 0);
	p->ops[j1].n = p->nops;
	p->depth = d0;
	MLCompile(g, nd->c, p);
	p->ops[j2].n = p->nops;
	return;
    case MN_FUNC:
	if (nd->nargs < 1 || nd->nargs > 8) {
	    p->bad = 1;
	    return;
	}
	for (k = 0; k < nd->nargs; k++) {
	    MLCompile(g, nd->args[k], p);
	}
	MLEmit(p, ML_FUNC, nd->fn, nd->nargs, 1 - nd->nargs);
	return;
    case MN_ASSIGN:
	MLCompile(g, nd->a, p);
	MLEmit(p, ML_STORE, nd->slot, 0, 0);
	return;
    case MN_SEQ:
	MLCompile(g, nd->a, p);
	MLEmit(p, ML_POP, 0, 0, -1);
	MLCompile(g, nd->b, p);
	return;
    case MN_ADD: case MN_SUB: case MN_MUL: case MN_DIV: case MN_MOD:
    case MN_POW: case MN_LT: case MN_LE: case MN_GT: case MN_GE:
    case MN_EQ: case MN_NE:
	MLCompile(g, nd->a, p);
	MLCompile(g, nd->b, p);
	MLEmit(p, ML_BIN, nd->kind, 0, -1);
	return;
    default:
	p->bad = 1;
	return;
    }
}

/* 1 : fait (les affectations dans vars) ; 0 : refus (comme MEval) */
static int
MLRun(const MLProg *p, MNum *vars)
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

static void
MLFree(MLProg *p)
{
    if (p->ops != NULL) {
	Tcl_Free(p->ops);
    }
    memset(p, 0, sizeof(*p));
}


/*
 * Programme sur des flottants seuls (le cas courant : des colonnes de
 * doubles) : la même expression en notation postfixe, évaluée sur une pile
 * de doubles, sans récursion. Admis quand chaque opération a un opérande
 * flottant (les variables, des doubles à l'exécution ; les constantes
 * entières seulement à côté d'un flottant), et que l'expression n'a ni
 * comparaison, ni ?:, ni fonction à résultat entier.
 */
enum {
    MD_VAR, MD_CONST, MD_ADD, MD_SUB, MD_MUL, MD_DIV, MD_POW, MD_NEG,
    MD_F1, MD_F2,
    MD_STORE, MD_POP		/* v18m : v = E ; a ; b (voie complexe) */
};

typedef struct MDOp {
    int op, arg;
    double k;
    Tcl_WideInt w;		/* constante du programme entier */
} MDOp;

typedef struct MDProg {
    MDOp *ops;
    int nops, cap, depth, maxDepth;
    int ok;
} MDProg;

/* 1 : flottant ; 0 : entier (constante) ; -1 : hors du programme */
static int
MDType(const MProg *g, int i)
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
	return MDType(g, nd->a) == 1 ? 1 : -1;
    case MN_ADD: case MN_SUB: case MN_MUL: case MN_DIV: case MN_POW:
	a = MDType(g, nd->a);
	b = MDType(g, nd->b);
	if (a < 0 || b < 0 || (a == 0 && b == 0)) {
	    return -1;
	}
	return 1;
    case MN_ASSIGN:			/* v18m : la voie complexe */
	return MDType(g, nd->a) == 1 ? 1 : -1;
    case MN_SEQ:
	return (MDType(g, nd->a) == 1 && MDType(g, nd->b) == 1) ? 1 : -1;
    case MN_FUNC:
	switch (nd->fn) {
	case MF_SQRT: case MF_SIN: case MF_COS: case MF_TAN: case MF_ASIN:
	case MF_ACOS: case MF_ATAN: case MF_SINH: case MF_COSH:
	case MF_TANH: case MF_EXP: case MF_LOG: case MF_LOG10:
	case MF_FLOOR: case MF_CEIL: case MF_DOUBLE: case MF_ABS:
	    return MDType(g, nd->args[0]) == 1 ? 1 : -1;
	case MF_POWF: case MF_ATAN2: case MF_FMOD: case MF_HYPOT:
	    return (MDType(g, nd->args[0]) == 1 && MDType(g, nd->args[1]) == 1)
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

static void
MDCompile(const MProg *g, int i, MDProg *d)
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
	MDCompile(g, nd->a, d);
	return;
    case MN_ASSIGN:			/* v18m */
	MDCompile(g, nd->a, d);
	MDEmit(d, MD_STORE, nd->slot, 0, 0);
	return;
    case MN_SEQ:
	MDCompile(g, nd->a, d);
	MDEmit(d, MD_POP, 0, 0, -1);
	MDCompile(g, nd->b, d);
	return;
    case MN_NEG:
	MDCompile(g, nd->a, d);
	MDEmit(d, MD_NEG, 0, 0, 0);
	return;
    case MN_FUNC:
	MDCompile(g, nd->args[0], d);
	if (nd->nargs == 2) {
	    MDCompile(g, nd->args[1], d);
	    MDEmit(d, MD_F2, nd->fn, 0, -1);
	} else {
	    MDEmit(d, MD_F1, nd->fn, 0, 0);
	}
	return;
    default:
	MDCompile(g, nd->a, d);
	MDCompile(g, nd->b, d);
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

/* 1 et *out ; 0 : l'élément passe par le chemin général (comme MEval) */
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
 * par zéro... (comme MEval).
 */
static int
MDXRun(const MDProg *d, double *vars)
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
 * v18m : la voie complexe par blocs. Dans un corps flottant (MDType == 1),
 * un sous-calcul qui ne lit aucune variable écrite par le corps (ni
 * affectation, ni séquence) ne dépend pas des éléments précédents : il se
 * calcule par blocs de MD_BLK éléments (MDRunBlock, comme type map), dans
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
static void
MHoistFind(const MProg *g, int i, const int *written, int *hmap, int *nh,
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
	MHoistFind(g, nd->a, written, hmap, nh, max);
	return;
    case MN_ADD: case MN_SUB: case MN_MUL: case MN_DIV: case MN_POW:
    case MN_SEQ:
	MHoistFind(g, nd->a, written, hmap, nh, max);
	MHoistFind(g, nd->b, written, hmap, nh, max);
	return;
    case MN_FUNC:
	for (k = 0; k < nd->nargs; k++) {
	    MHoistFind(g, nd->args[k], written, hmap, nh, max);
	}
	return;
    default:
	return;
    }
}

/* MDCompile, les sous-calculs hmap[noeud] >= 0 lus comme la variable
 * base + h */
static void
MDCompileH(const MProg *g, int i, MDProg *d, const int *hmap, int base)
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
	MDCompileH(g, nd->a, d, hmap, base);
	return;
    case MN_ASSIGN:
	MDCompileH(g, nd->a, d, hmap, base);
	MDEmit(d, MD_STORE, nd->slot, 0, 0);
	return;
    case MN_SEQ:
	MDCompileH(g, nd->a, d, hmap, base);
	MDEmit(d, MD_POP, 0, 0, -1);
	MDCompileH(g, nd->b, d, hmap, base);
	return;
    case MN_NEG:
	MDCompileH(g, nd->a, d, hmap, base);
	MDEmit(d, MD_NEG, 0, 0, 0);
	return;
    case MN_FUNC:
	MDCompileH(g, nd->args[0], d, hmap, base);
	if (nd->nargs == 2) {
	    MDCompileH(g, nd->args[1], d, hmap, base);
	    MDEmit(d, MD_F2, nd->fn, 0, -1);
	} else {
	    MDEmit(d, MD_F1, nd->fn, 0, 0);
	}
	return;
    default:
	MDCompileH(g, nd->a, d, hmap, base);
	MDCompileH(g, nd->b, d, hmap, base);
	MDEmit(d, nd->kind == MN_ADD ? MD_ADD : nd->kind == MN_SUB ? MD_SUB
		: nd->kind == MN_MUL ? MD_MUL : nd->kind == MN_DIV ? MD_DIV
		: MD_POW, 0, 0, -1);
	return;
    }
}

/*
 * Le même programme sur un bloc d'éléments (le « résumé » le temps d'une
 * opération) : chaque instruction s'applique au bloc entier, colonne par
 * colonne. L'interprétation se paie une fois par bloc, et les boucles simples
 * se vectorisent. Résultat identique à MDRun, élément par élément : les mêmes
 * opérations, dans le même ordre, et un élément est marqué (bad) exactement
 * quand MDRun le refuserait, c'est-à-dire quand une opération donne un
 * résultat non fini (les refus de domaine de MDRun, racine d'un négatif,
 * log de 0, division par 0, donnent tous un résultat non fini).
 *
 * Le contrôle est différé : +, -, * et la négation gardent un opérande non
 * fini non fini (inf*0 donne nan), donc on ne vérifie qu'avant une opération
 * qui pourrait le rendre fini (/, **, fonctions) et à la fin.
 */
#define MD_BLK 256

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
static MD_VECTORIZE void
MDRunBlock(const MDProg *d, double *const *cols, const MNum *vals, int nb,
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

static void
MProgFree(MProg *g)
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
static int
MNumOf(Tcl_Obj *o, MNum *out)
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

static void
PredProgFree(TclType *tp)
{
    if (tp->predProg != NULL && tp->predProg != (void *) 1) {
	PredNum *pn = (PredNum *) tp->predProg;
	int k;

	MProgFree(&pn->g);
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
	pn->root = MParse(&pn->g, Tcl_GetString(t), 0);
	for (k = 0; k < pn->g.nnames; k++) {
	    const char *nm = Tcl_GetString(pn->g.names[k]);

	    if (strcmp(nm, "__v") != 0 && strncmp(nm, "__g", 3) != 0) {
		bad = 1;
	    }
	}
	if (bad || pn->g.bad || pn->root < 0 || pn->g.nnames > 8) {
	    MProgFree(&pn->g);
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
	if (v == NULL || !MNumOf(v, &vars[k])) {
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

static int
PredCheck(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value)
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
	    && MEval(&pn->g, pn->root, vars, &out)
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

/* 24/11 : -fold {s init} : le corps donne la nouvelle valeur de s */
typedef struct MapFold {
    Tcl_Obj *name;
    Tcl_Obj *init;
} MapFold;

static int TypeMapCore(Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[], const MapFold *fold);
static int TypeMapList(Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[], const MapFold *fold);

/*
 * {x y z} $P(*.(a,b,c)) : à une liste de K variables répond une liste de K
 * colonnes de même longueur (ce que rend un chemin à plusieurs champs) ;
 * elle devient K couples x COLONNE.
 */
/*
 * type map -sum ... : la somme des résultats, comme ::tcl::mathop::+ sur la
 * liste (de gauche à droite) ; en C tant que les nombres le permettent,
 * sinon par ::tcl::mathop::+ lui-même.
 */
/*
 * 24/11 : type def T DEF {-compact}F ... : T, puis chaque forme F de T, de
 * même définition, qui ne diffère que par sa disposition (options de
 * disposition seules). F->formOf = T.
 */
static int TypeObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);

static int
TypeDefForms(Tcl_Interp *interp, TypeData *d, Tcl_Size objc,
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

	LocalWords(objv[k], &words, &nameObj, &keep);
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
    rc = TypeObjCmd(d, interp, 4, av);
    if (rc != TCL_OK) {
	return rc;
    }
    {
	/* le nom de base, sans ses options */
	Tcl_Obj *bn;

	LocalWords(objv[2], &words, &bn, &keep);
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
	rc = TypeObjCmd(d, interp, 4, av);
	if (rc != TCL_OK) {
	    /* tout ou rien : la base et les formes déjà faites sont retirées */
	    Tcl_Size kk;

	    for (kk = 2; kk < k; kk = (kk == 2) ? 4 : kk + 1) {
		Tcl_Obj *nn;

		LocalWords(objv[kk], &words, &nn, &keep);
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
	LocalWords(objv[k], &words, &fn, &keep);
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
	    if (!MNumOf(ev[i], &x)) {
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
	int ok = MNumOf(ev[0], &best);

	for (i = 1; i < n && ok; i++) {
	    int cmp;

	    ok = MNumOf(ev[i], &x);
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

/*
 * v17y : le relevé de type map (où est la falaise). Chaque appel au niveau
 * de l'utilisateur (type map, une boucle vectorisée) peut tenir un relevé :
 * les voies rapides y notent ce qu'elles ont fait, ou pourquoi elles se
 * sont retirées. type map -report varName ... le rend pour un appel ;
 * ::tcl::unsupported::mapreport on|off|clear|get l'agrège par lieu
 * d'appel. Sans relevé demandé : un pointeur NULL, rien d'autre.
 */
typedef struct MapRep {
    int depth;			/* l'appel de l'utilisateur qui le tient */
    int comp;			/* la composante en cours (-1 : le corps) */
    int ncomp;
    Tcl_Size elements;
    Tcl_Obj *inputs;		/* nom genre ... */
    Tcl_Obj *body;		/* une description par composante */
    const char *pass;
    Tcl_Obj *why;		/* pourquoi la voie rapide n'a pas servi */
    Tcl_WideInt blocks, elementwise, expr;
    Tcl_Obj *write;
    const char *prog;		/* v18m : la voie complexe : blocks, float,
				 * linear ou tree */
} MapRep;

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

/* « not vectorizable near "…" » : là où la lecture s'est arrêtée */
static Tcl_Obj *SHTreeText(Tcl_Interp *interp, Tcl_Obj *t, int bare);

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
    tx = SHTreeText(interp, g->badText, 0);
    Tcl_IncrRefCount(tx);
    s = Tcl_GetStringFromObj(tx, &l);
    r = Tcl_ObjPrintf("expr: not vectorizable near \"%.32s%s\"", s,
	    l > 32 ? "..." : "");
    Tcl_DecrRefCount(tx);
    return r;
}

static void
MapRepFree(MapRep *r)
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

/*
 * Le relevé global, par interpréteur : un dictionnaire par lieu d'appel
 * (procédure et ligne, ou fichier et ligne, ou le texte de la commande).
 */
typedef struct MapLog {
    int on;
    Tcl_Obj *d;			/* lieu -> statistiques */
} MapLog;

/* des relevés globaux en marche (dans un interpréteur au moins) : sans
 * eux, l'entrée ne cherche même pas la donnée de l'interpréteur */
static int mapLogAny = 0;

static void
MapLogDelete(void *cd, TCL_UNUSED(Tcl_Interp *))
{
    MapLog *l = (MapLog *) cd;

    if (l->on) {
	mapLogAny--;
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
static void
MapLogAdd(Tcl_Interp *interp, MapLog *l, const char *what, const MapRep *r,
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
static MapLog *
MapRepEnter(Tcl_Interp *interp, MapRep *r, MapRep **savePtr, int want)
{
    MapRepTsd *t = (MapRepTsd *) Tcl_GetThreadData(&mapRepKey,
	    sizeof(MapRepTsd));
    MapLog *l = mapLogAny ? (MapLog *) Tcl_GetAssocData(interp,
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

static void
MapRepLeave(MapRep *save)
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
static int
TypeMapUser(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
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
    l = MapRepEnter(interp, &rep, &save, repVar != NULL);
    if (repVar == NULL && l == NULL) {
	rc = TypeMapCmd(interp, ac, av);
	MapRepLeave(save);
	return rc;
    }
    rc = TypeMapCmd(interp, ac, av);
    MapRepLeave(save);
    if (rc != TCL_OK && rep.why == NULL) {
	RepSetObj(&rep.why, Tcl_ObjPrintf("error: %s",
		Tcl_GetString(Tcl_GetObjResult(interp))));
    }
    if (l != NULL) {
	MapLogAdd(interp, l, "type map", &rep, NULL);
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
    MapRepFree(&rep);
    return rc;
}

/* ::tcl::unsupported::mapreport on|off|clear|get */
static int
MapReportObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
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
	mapLogAny += !l->on;
	l->on = 1;
	break;
    case 1:
	mapLogAny -= l->on;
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
		    && FindRule(GetData(interp), t->under->name, t->name))) {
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
	rc = TypeMapList(interp, objc - 1, av, &cells);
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
	rc = TypeMapList(interp, objc - 2, av, &f);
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
    return TypeMapList(interp, objc, objv, NULL);
}

static int
TypeMapList(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[],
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
 * décide (MEval, expr, ou l'erreur). Les cases de flottants sont copiées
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
		    } else if (MNumOf(o, &t)) {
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
		    if (asIs && !(bad[e] && ibad[e]) && !MCanonText(o)) {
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
		if (j < np && MNumOf(parts[j], &t)
			&& !(asIs && !MCanonText(parts[j]))) {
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
 * compilé une fois (MExpr, MDCompile, MICompile) ; les appels suivants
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

    MProgFree(&e->g);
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
    e->root = MParse(&e->g, text, 0);
    if (e->root >= 0 && e->g.rawConst != NULL && !MFresh(&e->g, e->root)) {
	/* v18n : une constante qui peut être rendue telle quelle garde son
	 * écriture (0x1F, 1e3) : expr */
	MBadTree(&e->g, e->g.rawConst);
	e->root = -1;
    }
    if (!e->g.bad && MDType(&e->g, e->root) == 1) {
	MDCompile(&e->g, e->root, &e->dp);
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
		MDCompile(g, node, &s->p);
	    }
	    *out = s->p;
	    return;
	}
    }
    memset(out, 0, sizeof(*out));
    if (isInt) {
	MICompile(g, node, out);
    } else {
	MDCompile(g, node, out);
    }
    *owned = 1;
}

/* v18m : une petite réserve sur la pile pour les tableaux d'un appel
 * (au-delà : Tcl_Alloc) */
typedef struct MArena {
    union {
	char c[2048];
	double d;
	Tcl_WideInt w;
	void *p;
    } buf;
    size_t used;
} MArena;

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
	asIs = (root >= 0 && !g.bad && !MFresh(&g, root));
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
	    fIsNum = !TclIsAnnotated(fObj) && MNumOf(fObj, &fNum)
		    && !(asIs && !MCanonText(fObj));
	}
	for (i = 0; fast && i < g.nnames; i++) {
	    int loop = 0;

	    for (v = 0; v < total; v++) {
		loop |= (slotOf[v] == i);
	    }
	    if (!loop && i != fSlot) {
		Tcl_Obj *o = Tcl_ObjGetVar2(interp, g.names[i], NULL, 0);

		if (o == NULL || !MNumOf(o, &vals[i])
			|| (asIs && !MCanonText(o))) {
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
	    && !VecEnv(VEC_ENV_NOBLOCK)) {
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
		int dTyped = dblOK && MDType(&g, aSide ? R : L) == 1
			&& MDType(&g, aSide ? L : R) == 1;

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
		    MDRunBlock(split ? &dE : &dp, bcols, vals, nb,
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
			|| !MNumOf(lastVals[v], &vals[slotOf[v]])
			|| (asIs && !MCanonText(lastVals[v]))) {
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
	if (ok && MEval(&g, root, vals, &out)) {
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
				|| !MNumOf(lastVals[v2], &t2))) {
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
		fIsNum = !TclIsAnnotated(r) && MNumOf(r, &t)
			&& !(asIs && !MCanonText(r));
		if (fIsNum) {
		    fNum = t;
		}
		continue;
	    }
	    {
		MNum t;
		int isNum = !TclIsAnnotated(r) && MNumOf(r, &t)
			&& TclHasInternalRep(r, t.isD ? &tclDoubleType
			: &tclIntType) && MCanonText(r);	/* (v18n : un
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
	if (fast && !blk && n > 1 && !VecEnv(VEC_ENV_NOBLOCK)) {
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
	    || VecEnv(VEC_ENV_NOBLOCK)
	    || VecEnv(VEC_ENV_NOTUPLE)) {
	return 0;
    }
    /* les colonnes : une variable chacune (une varList de plusieurs noms
     * prend une liste d'autant de colonnes, comme TypeMapList) */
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

	root = MParse(&g[j], Tcl_GetString(parts[j]), 0);
	if (g[j].bad || MDType(&g[j], root) != 1) {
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
	MDCompile(&g[j], root, &dp[j]);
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

		if (o == NULL || !MNumOf(o, &vals[j][s])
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
	    MDRunBlock(&dp[j], ccols[j], vals[j], nb, scratch, cbad,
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
	    MProgFree(&g[j]);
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
static TclVecEachloopProc VecProcLoop;		/* v18m */
static TclVecEachloopProc VecGraphLoop;		/* v18n */
static int VecPCallForm(Tcl_Interp *interp, const char *body, Tcl_Size len);
static int VecGraphForm(Tcl_Interp *interp, const char *body, Tcl_Size len,
	int isLmap);
static void VecLastSet(Tcl_Interp *interp, const char *name);
static const char *VecLastTake(Tcl_Interp *interp);

int
TclVecEachloop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    int k, rc;
    static int init = 0;

    if (!init) {
	TclVecRegister("graph", VecGraphLoop, 3);	/* v18n, d'abord */
	TclVecRegister("procs", VecProcLoop, 2);	/* v18m */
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
static int
VecLastObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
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
static int
MFresh(const MProg *g, int i)
{
    const MNode *nd = &g->n[i];

    switch (nd->kind) {
    case MN_POS:
	return MFresh(g, nd->a);	/* (des parenthèses, ou +x) */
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

static int
VecEnv(int which)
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

    for (k = 0; mapFuncs[k].name != NULL; k++) {
	if ((Tcl_Size) strlen(mapFuncs[k].name) == len
		&& memcmp(mapFuncs[k].name, name, len) == 0) {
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
    root = MParse(&g, text, 0);
    ok = !g.bad;
    if (freshPtr != NULL) {
	*freshPtr = ok && root >= 0 && MFresh(&g, root);
    }
    MProgFree(&g);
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

#define VEC_IDX_MAXV 4
typedef struct VecIdx {
    int nv;
    Tcl_Obj *var[VEC_IDX_MAXV];
    Tcl_WideInt coef[VEC_IDX_MAXV];
    Tcl_WideInt c;
    int mod;			/* 0 ; 1 : modLit ; 2 : modVar */
    Tcl_WideInt modLit;
    Tcl_Obj *modVar;
} VecIdx;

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
 * avec affectations et séquences (MSeq), et évaluée par MEval sur un
 * tableau de variables à nous. Aucune variable Tcl n'est touchée avant la
 * fin ; à la fin, chaque variable écrite reçoit sa dernière valeur par
 * Tcl_ObjSetVar2 (donc par son contrat), et chaque variable de boucle son
 * dernier élément tel quel. Dès qu'une garde échoue (un élément qui n'est
 * pas un nombre, un débordement, une division par zéro, un incr devenu
 * double, une écriture finale refusée), rien n'a changé (ou tout est remis)
 * et la boucle ordinaire reprend depuis le début : elle donne le résultat
 * ou l'erreur à sa place.
 */

static int VecPlainVar(Tcl_Interp *interp, Tcl_Obj *name);
static int VecNumericContract(Tcl_Interp *interp, Tcl_Obj *name);
#define VEC_MIN 16		/* en dessous : la boucle ordinaire */
#define VEC_MIN_INDEX 4		/* v18m : lecture par indice, liste typée */
#define VEC_MIN_OBJ 10		/* v18m : liste non typée, champs d'objets */

/* la chaîne de o est-elle l'écriture canonique de son nombre (celle
 * qu'aurait un résultat d'expr) ? sans chaîne : oui */
static int
MCanonText(Tcl_Obj *o)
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
    if (!MNumOf(o, &v)) {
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
	if (g->n[i].kind == MN_ASSIGN && !MFresh(g, g->n[i].a)) {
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

typedef struct VecScriptEntry {
    Tcl_Size epoch;
    const char *why;		/* NULL : le corps se compile */
    MProg g;
    int root, asIs;
    int *written, *temp, *isInt;	/* par variable de g.names */
    Tcl_Obj *paths;		/* v18m : {vecP0 {a x} …}, ou NULL */
    VecIdx *pidx;		/* v18m, étape 3 : par chemin, l'indice
				 * analysé ({P IDX K}) ; nv = -1 : {a x} */
    Tcl_Size npaths;		/* v18m : les chemins, défaits une fois */
    Tcl_Obj **pvar, **pix;	/* par chemin : la variable, l'index */
    Tcl_WideInt *psub;		/* {P IDX K} : K, ou -1 */
    int *colOf;			/* par variable de g.names : son chemin, -1 */
    MLProg ml;			/* v18m : le corps en programme linéaire ... */
    int mlOK;
    MDProg dx;			/* ... et en programme flottant, s'il l'est */
    int dxOK;
    int nh;			/* v18m : les sous-calculs par blocs */
    MDProg *hp;			/* leurs programmes (slots du corps) */
    MDProg dres;		/* le résidu (slots nnames + h en plus) */
    int accW, accH, accOp;	/* résidu s = s op T : s, h, op ; accW -1 */
    int hDepth;			/* la pile la plus haute des hp */
} VecScriptEntry;

static void
VecScriptEntryFree(VecScriptEntry *ce)
{
    MProgFree(&ce->g);
    MLFree(&ce->ml);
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

typedef struct VecSlot {
    Tcl_Obj *obj;		/* le corps (sans référence : vérifié) */
    Tcl_Namespace *ns;
    Tcl_Size epoch;
    char *text;
    Tcl_Size len;
    VecScriptEntry *ce;		/* l'entrée de la table, ou NULL */
    int form[2];		/* type map : 0 inconnu, 1 oui, 2 non */
    Tcl_Obj *fex[2], *ffv[2];
    int fassign[2];
    int fpure[2], ffresh[2];	/* MapExprPure de fex, une fois */
    Tcl_Obj *vdup[4];		/* v18m : les copies des listes de noms de
				 * la voie simple (reprises si le texte est
				 * le même) */
    int nestKnown;		/* v18m : la forme imbriquée lue ... */
    void *nest;			/* ... (VecNest), ou NULL */
    int pcallKnown;		/* v18m : l'appel d'une procédure lu ... */
    void *pcall;		/* ... (VecPCall), ou NULL */
    void *graph;		/* v18n : le graphe du corps de lmap
				 * (VecGraph), NULL inconnu, 1 : aucun */
} VecSlot;

static void VecPCallFree(void *pv);
static void VecGraphFreeAny(void *pv);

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
    VecPCallFree(sl->pcall);
    VecGraphFreeAny(sl->graph);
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
static VecSlot *
VecSlotOf(Tcl_Interp *interp, Tcl_Obj *bodyObj)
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
    VecSlot *sl = VecSlotOf(interp, bodyObj);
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
	sl = VecSlotOf(interp, bodyObj);	/* (la case a été vidée) */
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
    ce->root = MParse(&ce->g, Tcl_GetString(exo), 1);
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
    MLCompile(&ce->g, ce->root, &ce->ml);
    ce->mlOK = !ce->ml.bad && ce->ml.maxDepth <= 64;
    if (MDType(&ce->g, ce->root) == 1) {
	MDCompile(&ce->g, ce->root, &ce->dx);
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
	MHoistFind(&ce->g, ce->root, ce->written, hmap, &nh, 16);
	if (nh > 0) {
	    ce->hp = (MDProg *) Tcl_Alloc(sizeof(MDProg) * (size_t) nh);
	    memset(ce->hp, 0, sizeof(MDProg) * (size_t) nh);
	    ce->nh = nh;
	    for (j = 0; j < ce->g.nn; j++) {
		if (hmap[j] >= 0) {
		    MDProg *hp = &ce->hp[hmap[j]];

		    MDCompile(&ce->g, j, hp);
		    if (hp->maxDepth > 32) {
			ok = 0;
		    }
		    if (hp->maxDepth > ce->hDepth) {
			ce->hDepth = hp->maxDepth;
		    }
		}
	    }
	    MDCompileH(&ce->g, ce->root, &ce->dres, hmap, ce->g.nnames);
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
static int
VecCellNum(const unsigned char *q, int ckind, int csize, MNum *out)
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
	ok = a != NULL && MNumOf(a, &va) && !va.isD
		&& (n < 2 || (b != NULL && MNumOf(b, &vb) && !vb.isD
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
	if (!MNumOf(ev[k], &v) || v.isD) {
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
		ok = VecCellNum(data + (size_t) idx[e] * stride, ckind, csize,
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
	if (!MNumOf(v, &out[e]) || (asIs && !MCanonText(v))) {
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
			!= TCL_OK || fv == NULL || !MNumOf(fv, &out[e])
			|| (asIs && !MCanonText(fv))) {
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
	if (!MNumOf(ev[e], &out[e]) || (asIs && !MCanonText(ev[e]))) {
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
 * lues par MDRunBlock). 1 : fait (les variables écrites dans dv) ; 0 : un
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

    if (ce->nh > 0 && !VecEnv(VEC_ENV_NOBLOCK)) {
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
		MDRunBlock(&ce->hp[h], w->bcols, vars, nb, w->scratch, bad,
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
		if (!MDXRun(&ce->dres, dv)) {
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
	if (!MDXRun(&ce->dx, dv)) {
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
	if (!VecPlainVar(interp, vname)) {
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
		    okc = VecCellNum(cd + (size_t) e2 * cs, ck, cz, &a[e2]);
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
		    if (iv == NULL || !MNumOf(iv, &mv) || mv.isD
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
		if (iv == NULL || !MNumOf(iv, &mv) || mv.isD || mv.w <= 0) {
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
	if (!VecPlainVar(interp, name) && !(written[i]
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
	    if (!MNumOf(cur, &vars[i]) || (asIs && !MCanonText(cur))) {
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
     * sur des doubles, sans MNum. Sinon le programme linéaire (MLRun), ou
     * l'arbre (MEval) ; tous trois donnent le même résultat.
     */
    if (ce->dxOK && !VecEnv(VEC_ENV_NOLINEAR)) {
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

			if (!MNumOf(el[e], &m) || m.isD != 1
				|| (asIs && !MCanonText(el[e]))) {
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
    useMl = ce->mlOK && !VecEnv(VEC_ENV_NOLINEAR);
    *progPtr = useMl ? "linear" : "tree";
    /* la boucle, en nombres bruts */
    for (e = 0; e < n; e++) {
	MNum out;

	for (i = 0; i < gp->nnames; i++) {
	    if (loopOf[i] >= nl) {
		vars[i] = colnum[loopOf[i] - nl][e];	/* v18m : colonne */
		continue;
	    }
	    if (loopOf[i] >= 0 && (!MNumOf(elems[loopOf[i]][e], &vars[i])
		    || (asIs && !MCanonText(elems[loopOf[i]][e])))) {
		*whyPtr = "an element that is not a number (in canonical "
			"form)";
		goto done;
	    }
	}
	if (!(useMl ? MLRun(&ce->ml, vars) : MEval(gp, root, vars, &out))) {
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
	    || VecEnv(VEC_ENV_NOVECLOOP)
	    || VecEnv(VEC_ENV_NOSCRIPTLOOP)) {
	return TCL_CONTINUE;
    }
    l = MapRepEnter(interp, &rep, &save, 0);
    rc = VecScriptRun(interp, objc, objv, &why, &n, &prog);
    MapRepLeave(save);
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
	    MapLogAdd(interp, l, "foreach", &rep, NULL);
	} else if (why != NULL && !VecTypemapForm(interp, objv[objc - 1])) {
	    /* (un corps de la forme de type map : son relevé suffit) */
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    MapLogAdd(interp, l, "foreach", NULL, why);
	    Tcl_RestoreInterpState(interp, st);
	}
	MapRepFree(&rep);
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
	DecrIf(nf->initName[k]);
	DecrIf(nf->initLit[k]);
	DecrIf(nf->initVar[k]);
    }
    for (k = 0; k < nf->nin; k++) {
	DecrIf(nf->inVar[k]);
	DecrIf(nf->inList[k]);
    }
    DecrIf(nf->inner);
    DecrIf(nf->res);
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
		DecrIf(nm);
		DecrIf(lit);
		DecrIf(var);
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
		    DecrIf(v);
		    DecrIf(l);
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
		DecrIf(nm);
	    } else {
		nf->res = nm;
		Tcl_IncrRefCount(nm);
		phase = 2;
	    }
	} else {
	    ok = 0;
	}
	DecrIf(c0);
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

	    if (!VecCellNum(cd + (size_t) k * cs, ck, cz, &v) || v.isD != 1) {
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

	if (!MNumOf(ev[k], &v) || v.isD != 1 || (asIs && !MCanonText(ev[k]))) {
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
    if (!VecPlainVar(interp, outName)) {
	goto refuse;
    }
    for (k = 0; k < nf->nin; k++) {
	if (!VecPlainVar(interp, nf->inVar[k])) {
	    goto refuse;
	}
    }
    for (k = 0; k < nf->ninit; k++) {
	if (!VecPlainVar(interp, nf->initName[k])) {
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

	    if (!MNumOf(TCL_ANNOT_CONTENT(initVal[b]), &v) || v.isD != 1
		    || (ce->asIs && !MCanonText(initVal[b]))) {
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
	    if (!MNumOf(TCL_ANNOT_CONTENT(fv), &v) || v.isD != 1
		    || (ce->asIs && !MCanonText(fv))) {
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
	    || VecEnv(VEC_ENV_NOVECLOOP) || VecEnv(VEC_ENV_NONEST)) {
	return TCL_CONTINUE;
    }
    sl = VecSlotOf(interp, objv[3]);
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
    l = MapRepEnter(interp, &rep, &save, 0);
    rc = VecNestRun(interp, nf, outName, objv[2], &why, &n, &prog);
    MapRepLeave(save);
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
	    MapLogAdd(interp, l, "lmap", &rep, NULL);
	} else if (rc == TCL_CONTINUE && why != NULL) {
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    MapLogAdd(interp, l, "lmap", NULL, why);
	    Tcl_RestoreInterpState(interp, st);
	}
	MapRepFree(&rep);
    }
    return rc;
}

/*
 * ::tcl::unsupported::storage VALUE (v18m) : comment le contenu est rangé,
 * pour comparer un profil de chemin à la lecture réelle. Lecture seule.
 */
static int
StorageObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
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
static int
ScriptProfileObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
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
static int
VecPlainVar(Tcl_Interp *interp, Tcl_Obj *name)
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

    if (!mapLogAny && objc >= 4) {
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
	VecSlot *sl = (objc >= 2) ? VecSlotOf(interp, objv[objc - 1]) : NULL;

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
    l = MapRepEnter(interp, &rep, &save, 0);
    rc = VecTypeMapRun(interp, isLmap, objc, ov, &why);
    MapRepLeave(save);
    if (l != NULL) {
	/* v17y : le relevé global (une boucle candidate seulement) */
	if (rc == TCL_OK || rc == TCL_ERROR) {
	    MapLogAdd(interp, l, isLmap ? "lmap" : "foreach", &rep, NULL);
	} else if (why != NULL) {
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    MapLogAdd(interp, l, isLmap ? "lmap" : "foreach", NULL, why);
	    Tcl_RestoreInterpState(interp, st);
	}
	MapRepFree(&rep);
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
	    || VecEnv(VEC_ENV_NOVECLOOP) || objc < 4
	    || (objc % 2) != 0) {
	return TCL_CONTINUE;
    }
    {
	/* v18m : le verdict de VecBodyForm, gardé dans la case du corps (le
	 * corps n'est plus relu à chaque appel) */
	VecSlot *sl = VecSlotOf(interp, objv[objc - 1]);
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
	    sl = VecSlotOf(interp, objv[objc - 1]);
	    sl->form[li] = 2;
	    return TCL_CONTINUE;
	} else {
	    sl = VecSlotOf(interp, objv[objc - 1]);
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
		|| nv != 1 || !VecPlainVar(interp, vv[0])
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

	if (!VecPlainVar(interp, fv)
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
	rc = TypeMapList(interp, ac, av, &f);
    } else {
	rc = TypeMapList(interp, ac, av, NULL);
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
	ok = VecPCallForm(interp, body, len);
    }
    if (!ok) {
	/* v18n : un lmap dont le corps est un graphe qui appelle une
	 * procédure typée, un foreach et ses plis */
	ok = VecGraphForm(interp, body, len, isLmap);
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
static int
VecForObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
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
    if (TclTypeOpsMode() == TCL_TYPE_OPS_OFF || VecEnv(VEC_ENV_NOVECLOOP)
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

static int
VecLoopObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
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

/*
 * type repeat T N ?valeur? (v17t) : une liste list.T de N fois la valeur ;
 * type repeat -into L N ?valeur? : une valeur de type L (son élément ; une
 * longueur fixée par L est vérifiée). Par défaut, le zéro de l'élément (0,
 * ou 0.0 pour un flottant ; demandé sinon). La valeur est vérifiée une
 * fois ; toujours en cases quand l'élément en a une forme : codée une fois
 * et recopiée par blocs (TclCompactRepeat). Sinon la même valeur partagée.
 */
static int
TypeRepeatCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    TclType *tp, *et;
    Tcl_Size n, len, k;
    const char *tn;
    Tcl_Obj *v, *c = NULL, *content = NULL, *res = NULL, *z = NULL;
    int rc = TCL_ERROR;

    int into = (objc >= 3 && strcmp(Tcl_GetString(objv[2]), "-into") == 0);

    if (into) {
	objv++;
	objc--;			/* -into L : L à la place de T */
    }
    if (objc != 4 && objc != 5) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj("wrong # args: should be "
		"\"type repeat type count ?value?\" or \"type repeat -into "
		"listType count ?value?\"", -1));
	Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
	return TCL_ERROR;
    }
    tn = Tcl_GetStringFromObj(objv[2], &len);
    if ((tp = TclTypeParse(interp, tn, len)) == NULL) {
	return TCL_ERROR;
    }
    if (!into) {
	et = tp;
	if ((tp = TclTypeListOf(interp, et)) == NULL) {
	    return TCL_ERROR;
	}
    } else if (tp->kind != TCLT_LIST || (et = tp->elem) == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"type repeat: \"%s\" is not a list type", tn));
	return TCL_ERROR;
    }
    if (Tcl_GetSizeIntFromObj(interp, objv[3], &n) != TCL_OK) {
	return TCL_ERROR;
    }
    if (n < 0) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"type repeat: bad count \"%s\"", Tcl_GetString(objv[3])));
	return TCL_ERROR;
    }
    if ((tp->arity >= 0 && n != tp->arity) || (tp->lenRange
	    && (n < tp->lenMin || (tp->lenMax >= 0 && n > tp->lenMax)))) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"type repeat: %" TCL_SIZE_MODIFIER "d elements do not fit "
		"in %s", n, tn));
	return TCL_ERROR;
    }
    if (objc == 5) {
	v = objv[4];
    } else {
	/* le zéro d'un élément numérique : refuse un mot, accepte 0 */
	Tcl_Obj *w = Tcl_NewStringObj("x", 1), *h = Tcl_NewStringObj("0.5", 3);

	Tcl_IncrRefCount(w);
	Tcl_IncrRefCount(h);
	z = Tcl_NewStringObj("0", 1);
	Tcl_IncrRefCount(z);
	if (TclTypeValidate(NULL, et, w, -1, NULL) == TCL_OK
		|| TclTypeValidate(NULL, et, z, -1, NULL) != TCL_OK) {
	    Tcl_DecrRefCount(w);
	    Tcl_DecrRefCount(h);
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "type repeat: a value is needed for elements of type %s",
		    et->name));
	    goto done;
	}
	if (TclTypeValidate(NULL, et, h, -1, NULL) == TCL_OK) {
	    Tcl_DecrRefCount(z);
	    z = Tcl_NewStringObj("0.0", 3);
	    Tcl_IncrRefCount(z);
	}
	Tcl_DecrRefCount(w);
	Tcl_DecrRefCount(h);
	v = z;
    }
    if ((c = TclTypedConform(interp, et, v)) == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("type repeat: value: %s",
		Tcl_GetString(Tcl_GetObjResult(interp))));
	goto done;
    }
    Tcl_IncrRefCount(c);
    content = TclCompactRepeat(tp, c, n);
    if (content != NULL) {
	res = TclNewAnnotatedOwn(content, TclTypeRefFor(interp, tp, -1));
    } else {
	/* des objets : la même valeur partagée, la liste mise au type L
	 * (éléments identiques : vérifiés une fois, ValidateG) */
	Tcl_Obj **ev = NULL, *lst, *cc, *bare = NULL;
	TclType *at = NULL;

	if (TclIsAnnotated(c) && TclAnnotNotes(c) == NULL
		&& TclAnnotInfo(c, &bare, &at, NULL, NULL) == 1 && at == et
		&& bare != NULL && !TclIsAnnotated(bare)) {
	    /* l'élément de son propre type, sans notes : son contenu nu,
	     * comme dans une liste typée */
	    Tcl_IncrRefCount(bare);
	    Tcl_DecrRefCount(c);
	    c = bare;
	}
	if (n > 0) {
	    ev = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) n);
	    for (k = 0; k < n; k++) {
		ev[k] = c;
	    }
	}
	lst = Tcl_NewListObj(n, ev);
	if (ev != NULL) {
	    Tcl_Free(ev);
	}
	Tcl_IncrRefCount(lst);
	if (!TclIsAnnotated(c)) {
	    /* un élément nu, déjà vérifié, et la longueur aussi : la liste
	     * neuve prise telle quelle */
	    res = TclNewAnnotatedOwn(lst, TclTypeRefFor(interp, tp, -1));
	    Tcl_DecrRefCount(lst);
	    goto set;
	}
	cc = TclTypedConform(interp, tp, lst);
	if (cc == NULL) {
	    Tcl_DecrRefCount(lst);
	    goto done;
	}
	if (cc == lst && lst->refCount == 1 && TclIsAnnotated(cc) == 0) {
	    /* la liste neuve, à nous seuls : prise telle quelle */
	    res = TclNewAnnotatedOwn(lst, TclTypeRefFor(interp, tp, -1));
	    Tcl_DecrRefCount(lst);
	} else {
	    Tcl_IncrRefCount(cc);
	    res = TclNewAnnotated(interp, tp, -1, cc);
	    Tcl_DecrRefCount(cc);
	    Tcl_DecrRefCount(lst);
	}
    }
  set:
    Tcl_SetObjResult(interp, res);
    rc = TCL_OK;
  done:
    if (c != NULL) {
	Tcl_DecrRefCount(c);
    }
    if (z != NULL) {
	Tcl_DecrRefCount(z);
    }
    return rc;
}

static int
TypeObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    TypeData *d = (TypeData *) clientData;
    const char *sub;

    if (objc < 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "subcommand ?arg ...?");
	return TCL_ERROR;
    }
    if (objc == 2) {
	/* type {T}mot (v16m) : le cast explicite ; la commande reçoit le mot
	 * et résout son annotation. */
	Tcl_Obj *res = NULL;
	int urc = CastWordUnfold(interp, objv[1]);	/* v16r : {*}T, {**}T */

	if (urc != TCL_CONTINUE) {
	    return urc;
	}
	switch (TclAnnotCastWord(interp, objv[1], &res)) {
	case TCL_OK:
	    Tcl_SetObjResult(interp, res);
	    return TCL_OK;
	case TCL_ERROR:
	    return TCL_ERROR;
	}
    }
    sub = Tcl_GetString(objv[1]);
    if (strcmp(sub, "def") == 0 || strcmp(sub, "define") == 0
	    || strcmp(sub, "alias") == 0) {
	int isAlias = (strcmp(sub, "alias") == 0), compact = 0, rc;
	Tcl_Obj *words, *nameObj, **wv;
	TclObjVec keep = {NULL, 0, 0};
	Tcl_Size nw, k;

	if (objc == 3 && !isAlias) {
	    return TypeDefShow(interp, objv[2]);	/* v16o */
	}
	if (objc > 4 && !isAlias) {
	    return TypeDefForms(interp, d, objc, objv);	/* 24/11 */
	}
	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, isAlias ? "name definition"
		    : "name ?definition?");
	    return TCL_ERROR;
	}
	/* type def {-compact}T ... : options sur le nom du type */
	LocalWords(objv[2], &words, &nameObj, &keep);
	Tcl_IncrRefCount(words);
	Tcl_ListObjGetElements(NULL, words, &nw, &wv);
	for (k = 0; k < nw; k++) {
	    const char *w = Tcl_GetString(wv[k]);

	    const char *dot = strchr(w, '.'), *eq = strchr(w, '=');
	    size_t base = dot ? (size_t) (dot - w)
		    : eq ? (size_t) (eq - w) : strlen(w);

	    if (!isAlias && (dot != NULL || eq != NULL)
		    && base == 8 && strncmp(w, "-compact", 8) == 0) {
		ERR(interp, "OPTION", "type def: option {%.*s} takes no "
			"sub-option or value: {%s}", (int) base, w, w);
		Tcl_DecrRefCount(words);
		TclVecFree(&keep);
		return TCL_ERROR;
	    }
	    if (strcmp(w, "-compact") == 0 && !isAlias) {
		compact = 1;
	    } else if ((strcmp(w, "-strict") == 0
		    || strcmp(w, "-deduce") == 0) && !isAlias) {
		/* v16w : il n'y a plus de régimes de somme */
		ERR(interp, "OPTION", "type def: {%s} is gone: a sum (\",\") "
			"always writes its variant in its value (v 5), and a "
			"union (\"|\") must be disjoint, so nothing is ever "
			"guessed", w);
		Tcl_DecrRefCount(words);
		TclVecFree(&keep);
		return TCL_ERROR;
	    } else {
		ERR(interp, "OPTION", "type %s: unknown option {%s}%s", sub, w,
			isAlias ? " (an alias is not a new type: it takes no "
			"option)" : ": must be {-compact}");
		Tcl_DecrRefCount(words);
		TclVecFree(&keep);
		return TCL_ERROR;
	    }
	}
	Tcl_DecrRefCount(words);
	if (compact && strchr(Tcl_GetString(nameObj), '(') != NULL) {
	    ERR(interp, "OPTION", "type def {-compact}: not yet for a type "
		    "family (%s)", Tcl_GetString(nameObj));
	    TclVecFree(&keep);
	    return TCL_ERROR;
	}
	{
	    /* v16u : le nom sous lequel le type est rangé (::geom::point) */
	    Tcl_DString qd;

	    if (TclTypesQualify(interp, d, Tcl_GetString(nameObj), &qd)
		    != TCL_OK) {
		TclVecFree(&keep);
		return TCL_ERROR;
	    }
	    nameObj = Tcl_NewStringObj(Tcl_DStringValue(&qd),
		    Tcl_DStringLength(&qd));
	    Tcl_DStringFree(&qd);
	    TclVecAdd(&keep, nameObj);
	}
	rc = TypeDefine(interp, d, nameObj, objv[3], isAlias);
	if (rc == TCL_OK && compact) {
	    const char *nm = Tcl_GetString(nameObj);
	    Tcl_HashEntry *h = Tcl_FindHashEntry(&d->names, nm);
	    TclType *tp = (h != NULL) ? (TclType *) Tcl_GetHashValue(h) : NULL;

	    /*
	     * Une liste dont les éléments ont une disposition en cases, ou un
	     * produit qui en a une : toute liste de ce produit sera en cases
	     * (comme une struct C), y compris dans le champ d'un autre produit.
	     */
	    if (tp == NULL || !((tp->kind == TCLT_LIST && tp->elem != NULL
		    && TclCompactLayoutOf(tp->elem) != NULL)
		    || (tp->kind == TCLT_PRODUCT
		    && TclCompactLayoutOf(tp) != NULL))) {
		ERR(interp, "COMPACT", "type def {-compact}%s: only a list of "
			"fixed-size scalars (int(s,n), int(u,n) with n = 8, 16, "
			"32 or 64, double, double(32|64)), of products of them or of "
			"fixed-size lists list(n) of them (at most 4096 parts per "
			"element), or such a product, "
			"can be compact, not %s", nm,
			tp != NULL ? tp->name : "?");
		if (h != NULL) {
		    Tcl_DeleteHashEntry(h);	/* la définition est annulée */
		    d->gen++;
		}
		rc = TCL_ERROR;
	    } else {
		tp->compactWanted = 1;
	    }
	}
	if (rc == TCL_OK) {
	    /*
	     * v18m : le type est complet (forme compacte comprise) : son
	     * profil se calcule maintenant, une fois pour toutes.
	     */
	    Tcl_HashEntry *h = Tcl_FindHashEntry(&d->names,
		    Tcl_GetString(nameObj));

	    if (h != NULL) {
		(void) TclTypeProfileOf((TclType *) Tcl_GetHashValue(h));
	    }
	}
	TclVecFree(&keep);
	return rc;
    }
    if (strcmp(sub, "forget") == 0) {
	{
	    /* v16u : chaque nom résolu en son nom rangé (::geom::point) */
	    Tcl_Size i, n = objc - 2;
	    Tcl_Obj **keys = (Tcl_Obj **) Tcl_Alloc(
		    (n > 0 ? n : 1) * sizeof(Tcl_Obj *));
	    int rc;

	    for (i = 0; i < n; i++) {
		const char *nm = Tcl_GetString(objv[i + 2]);
		Tcl_HashEntry *h = TclTypesFindName(interp, d, &d->names, nm,
			-1, NULL, NULL);
		Tcl_HashTable *t = &d->names;

		if (h == NULL) {
		    h = TclTypesFindName(interp, d, &d->generics, nm, -1, NULL,
			    NULL);
		    t = &d->generics;
		}
		keys[i] = (h != NULL) ? Tcl_NewStringObj(
			(const char *) Tcl_GetHashKey(t, h), TCL_AUTO_LENGTH)
			: objv[i + 2];
		Tcl_IncrRefCount(keys[i]);
	    }
	    rc = TypeForgetCmd(interp, d, n, keys);
	    for (i = 0; i < n; i++) {
		Tcl_DecrRefCount(keys[i]);
	    }
	    Tcl_Free(keys);
	    return rc;
	}
    }
    if (strcmp(sub, "convert") == 0) {
	if (objc != 5) {
	    Tcl_WrongNumArgs(interp, 2, objv, "from to lambda");
	    return TCL_ERROR;
	}
	return TypeConvertCmd(interp, d, objv[2], objv[3], objv[4]);
    }
    if (strcmp(sub, "get") == 0) {
	return TypeGetCmd(interp, objc, objv);
    }
    if (strcmp(sub, "export") == 0) {
	/* type {c!}export T ... : la cible est une annotation locale sur le
	 * verbe */
	Tcl_Obj *words, *verb, *tg;
	TclObjVec keep = {NULL, 0, 0};
	Tcl_Size nw;
	int rc = TCL_ERROR;

	nw = LocalWords(objv[1], &words, &verb, &keep);
	Tcl_IncrRefCount(words);
	if (nw != 1) {
	    ERR(interp, "EXPORT", "type export needs one target: "
		    "type {c!}export T ?T ...?");
	} else {
	    const char *t;

	    Tcl_ListObjIndex(NULL, words, 0, &tg);
	    t = Tcl_GetString(tg);
	    if (strcmp(t, "c!") == 0) {
		rc = TypeCCmd(interp, objc, objv);
	    } else if (strcmp(t, "llvm!") == 0) {
		ERR(interp, "EXPORT", "type export: the target llvm! is not "
			"available yet: must be c!");
	    } else {
		ERR(interp, "EXPORT", "type export: unknown target {%s}: must be "
			"c!", t);
	    }
	}
	Tcl_DecrRefCount(words);
	TclVecFree(&keep);
	return rc;
    }
    if (strcmp(sub, "is") == 0) {
	return TypeIsCmd(interp, objc, objv);
    }
    if (strcmp(sub, "cast") == 0) {
	/*
	 * type cast T valeur : le résolveur d'un constructeur, sans
	 * variable. T est empilé sur la valeur, puis la pile est résolue
	 * comme dans "set y {T}$valeur".
	 */
	Tcl_Obj *pushed, *res = NULL;
	int rc;

	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "type value");
	    return TCL_ERROR;
	}
	{
	    Tcl_Size tl;
	    const char *tt = Tcl_GetStringFromObj(objv[2], &tl);

	    if (TclTypeParse(interp, tt, tl) == NULL) {
		/* S.v : une variante d'une somme (comme {S/v}$x). */
		const char *dot = strrchr(tt, '/');
		TclType *sum = (dot != NULL && dot > tt)
			? TclTypeParse(interp, tt, dot - tt) : NULL;

		if (sum == NULL || sum->kind != TCLT_SUM
			|| TclTypeFieldIndex(sum, dot + 1) < 0) {
		    (void) TclTypeParse(interp, tt, tl);	/* le message */
		    return TCL_ERROR;
		}
		Tcl_ResetResult(interp);
	    }
	}
	pushed = TclAnnotPush(objv[3], objv[2]);
	Tcl_IncrRefCount(pushed);
	rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &res);
	if (rc == TCL_OK) {
	    Tcl_SetObjResult(interp, res);
	}
	Tcl_DecrRefCount(pushed);
	return rc;
    }
    if (strcmp(sub, "match") == 0) {
	return TypeMatchCmd(interp, objc, objv);	/* v18g */
    }
    if (strcmp(sub, "var") == 0) {
	if (objc != 3) {
	    Tcl_WrongNumArgs(interp, 2, objv, "varName");
	    return TCL_ERROR;
	}
	return TclTypedVarTypeOf(interp, objv[2]);	/* v18h */
    }
    if (strcmp(sub, "deref") == 0) {
	return TypeDerefCmd(interp, objc, objv);
    }
    if (strcmp(sub, "meta") == 0) {
	return TypeMetaCmd(interp, objc, objv);	/* v17e */
    }
    if (strcmp(sub, "canonic") == 0) {
	return TypeCanonicCmd(interp, objc, objv);	/* v17c */
    }
    if (strcmp(sub, "parse") == 0) {
	return TypeParseCmd(interp, objc, objv);	/* v17c */
    }
    if (strcmp(sub, "proc") == 0) {
	return TypeProcCmd(interp, objc, objv);	/* v16p */
    }
    if (strcmp(sub, "call") == 0) {
	return TypeCallCmd(interp, objc, objv);	/* v16z */
    }
    if (strcmp(sub, "binary") == 0) {
	return TypeBinaryCmd(interp, objc, objv);
    }
    if (strcmp(sub, "debug") == 0) {
	return TclTypeDebugCmd(interp, objc, objv);	/* v16y */
    }
    if (strcmp(sub, "map") == 0) {
	return TypeMapUser(interp, objc, objv);	/* 23/11, v17y */
    }
    if (strcmp(sub, "repeat") == 0) {
	return TypeRepeatCmd(interp, objc, objv);	/* v17t */
    }
    if (strcmp(sub, "ops") == 0) {
	/* 23/11 : type ops TYPE : la spécialisation choisie pour TYPE (son
	 * nom), ou rien si TYPE n'a que le chemin général */
	TclType *tp;
	const char *w, *nm;
	Tcl_Size len;

	if (objc != 3) {
	    Tcl_WrongNumArgs(interp, 2, objv, "type");
	    return TCL_ERROR;
	}
	w = Tcl_GetStringFromObj(objv[2], &len);
	tp = TclTypeParse(interp, w, len);
	if (tp == NULL) {
	    return TCL_ERROR;
	}
	nm = TclTypeOpsName(tp);
	Tcl_SetObjResult(interp, Tcl_NewStringObj(nm ? nm : "", -1));
	return TCL_OK;
    }
    if (strcmp(sub, "eq") == 0) {
	/* v17z : type eq A B : le même type résolu (variante comprise), ni
	 * la valeur ni les notes */
	Tcl_Obj *ga, *gb, *av[3];
	int same;

	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "value value");
	    return TCL_ERROR;
	}
	{
	    /* v18f : deux valeurs typées ; une valeur nue n'a pas de type à
	     * comparer (type eq mm kg : deux chaînes, pas deux types) */
	    int k;

	    for (k = 2; k < 4; k++) {
		TclType *kt = NULL;

		if (TclAnnotInfo(objv[k], NULL, &kt, NULL, NULL) != 1
			|| kt == NULL) {
		    ERR(interp, "EQ", "type eq: the value \"%s\" has no type: "
			    "type eq compares the types of two values (for a "
			    "value and a type, write type is T $v; for two "
			    "types, type include)", Tcl_GetString(objv[k]));
		    return TCL_ERROR;
		}
	    }
	}
	av[0] = objv[0];
	av[1] = objv[1];
	av[2] = objv[2];
	if (TypeGetCmd(interp, 3, av) != TCL_OK) {
	    return TCL_ERROR;
	}
	ga = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(ga);
	av[2] = objv[3];
	if (TypeGetCmd(interp, 3, av) != TCL_OK) {
	    Tcl_DecrRefCount(ga);
	    return TCL_ERROR;
	}
	gb = Tcl_GetObjResult(interp);
	same = (strcmp(Tcl_GetString(ga), Tcl_GetString(gb)) == 0);
	Tcl_DecrRefCount(ga);
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(same));
	return TCL_OK;
    }
    if (strcmp(sub, "include") == 0) {
	/* v17z : type include U T : toute valeur de T entre dans U sans
	 * cast ni échec possible, égale à elle-même ; T peut être S.v */
	TclType *u, *t;
	Tcl_Size ul, tl;
	const char *ut, *tt;
	int tv = -1;

	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "type type");
	    return TCL_ERROR;
	}
	ut = Tcl_GetStringFromObj(objv[2], &ul);
	tt = Tcl_GetStringFromObj(objv[3], &tl);
	u = ParseTypeOrVariant(interp, ut, ul);
	if (u == NULL) {
	    goto notAType;
	}
	if (!TypeParsesQuietly(interp, tt, tl)) {
	    t = ParseTypeOrVariant(interp, tt, tl);
	    if (t == NULL) {
		goto notAType;
	    }
	    if (t->kind == TCLT_SUM) {
		/* S/v : une valeur de la variante v de S */
		const char *dot = strrchr(tt, '/');
		Tcl_Obj *nm = Tcl_NewStringObj(dot + 1, -1);

		Tcl_IncrRefCount(nm);
		tv = (int) TclTypeFieldIndex(t, Tcl_GetString(nm));
		Tcl_DecrRefCount(nm);
	    }
	} else {
	    t = TclTypeParse(interp, tt, tl);
	}
	if (tv >= 0) {
	    /* S/v dans U : U inclut S, ou U inclut la charge de v (une somme
	     * se lit comme sa variante) quand U n'est pas une somme */
	    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(TypeIncludes(u, t, 0)
		    || (u->kind != TCLT_SUM && t->fields[tv].type != NULL
		    && TypeIncludes(u, t->fields[tv].type, 0))));
	    return TCL_OK;
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(TypeIncludes(u, t, 0)));
	return TCL_OK;

      notAType:
	/* v18f : une valeur à la place d'un type : le dire */
	Tcl_AppendResult(interp, " (type include takes two types; for a "
		"value, write type is ", ut, " $value)", (char *) NULL);
	return TCL_ERROR;
    }
    if (strcmp(sub, "literal") == 0 || (strcmp(sub, "variant") == 0
	    && objc >= 4 && strcmp(Tcl_GetString(objv[2]), "-of") == 0)) {
	/*
	 * v17z : type variant -of T ?NAME? : les variantes nommées de T (ou
	 * le type de la charge de NAME) ; type literal -of T : ses littéraux.
	 */
	int lit = (sub[0] == 'l');
	TclType *tp;
	Tcl_Obj *res;
	Tcl_Size i, tl;
	const char *tt;

	if (lit ? (objc != 4 || strcmp(Tcl_GetString(objv[2]), "-of") != 0)
		: (objc != 4 && objc != 5)) {
	    Tcl_WrongNumArgs(interp, 2, objv, lit ? "-of type"
		    : "-of type ?variant?");
	    return TCL_ERROR;
	}
	tt = Tcl_GetStringFromObj(objv[3], &tl);
	tp = (tl > 0) ? ParseTypeOrVariant(interp, tt, tl) : NULL;
	if (tp == NULL) {
	    if (tl == 0) {
		ERR(interp, "VARIANT", "type %s -of: empty type name", sub);
	    }
	    return TCL_ERROR;
	}
	while (tp->kind != TCLT_SUM && tp->under != NULL) {
	    tp = tp->under;		/* un nominal sur une somme */
	}
	if (tp->kind != TCLT_SUM) {
	    ERR(interp, "VARIANT", "type %s -of: %s is not a sum", sub,
		    tp->name);
	    return TCL_ERROR;
	}
	if (objc == 5) {
	    Tcl_Size k = TclTypeFieldIndex(tp, Tcl_GetString(objv[4]));

	    if (k < 0 || tp->fields[k].type == NULL) {
		ERR(interp, "VARIANT", "type variant -of %s: no variant \"%s\""
			"%s", tp->name, Tcl_GetString(objv[4]),
			(k >= 0 || SumLiteralIndex(tp, objv[4]) >= 0)
			? " (a literal of it: a literal has no payload)" : "");
		return TCL_ERROR;
	    }
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    tp->fields[k].type->name, TCL_AUTO_LENGTH));
	    return TCL_OK;
	}
	res = Tcl_NewListObj(0, NULL);
	for (i = 0; i < tp->nfields; i++) {
	    if (lit && tp->fields[i].type == NULL
		    && tp->fields[i].literal != NULL) {
		Tcl_ListObjAppendElement(NULL, res, tp->fields[i].literal);
	    } else if (!lit && tp->fields[i].type != NULL
		    && tp->fields[i].name != NULL) {
		Tcl_ListObjAppendElement(NULL, res, tp->fields[i].name);
	    }
	}
	Tcl_SetObjResult(interp, res);
	return TCL_OK;
    }
    if (strcmp(sub, "variant") == 0) {
	/* v16w : type variant VALEUR : le nom de la variante d'une valeur
	 * d'une somme ou d'une union ; v18e : un littéral, son nom ; avec
	 * NAME, la même charge sous la variante NAME (une nouvelle valeur) */
	TclType *tp = NULL;
	Tcl_Obj *content = NULL;
	int v = -1;

	if (objc != 3 && objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "value ?variant?");
	    return TCL_ERROR;
	}
	if (TclAnnotInfo(objv[2], &content, &tp, &v, NULL) != 1
		|| tp == NULL) {
	    ERR(interp, "VARIANT", "type variant: the value \"%s\" has no "
		    "type", Tcl_GetString(objv[2]));
	    return TCL_ERROR;
	}
	if (tp->kind != TCLT_SUM) {
	    ERR(interp, "VARIANT", "type variant: the value is a %s, not a "
		    "sum", tp->name);
	    return TCL_ERROR;
	}
	if (TclSumTagged(tp)) {
	    v = TclSumDecode(tp, content, NULL);
	} else if (v < 0) {
	    TclTypeValidate(NULL, tp, content, -1, &v);
	}
	if (objc == 4) {
	    /* réétiqueter : la même charge, lue sous la variante NAME */
	    Tcl_Size k = TclTypeFieldIndex(tp, Tcl_GetString(objv[3]));
	    Tcl_Obj *copy, *nv;

	    if (k < 0 && (k = SumLiteralIndex(tp, objv[3])) >= 0) {
		/* v18e : un littéral, variante à valeur unique : la valeur
		 * doit être ce littéral */
		if (strcmp(Tcl_GetString(content),
			Tcl_GetString(tp->fields[k].literal)) != 0) {
		    ERR(interp, "VARIANT", "type variant: the variant %s of %s "
			    "is the value \"%s\", not \"%s\"",
			    Tcl_GetString(objv[3]), tp->name,
			    Tcl_GetString(tp->fields[k].literal),
			    Tcl_GetString(content));
		    return TCL_ERROR;
		}
		nv = TclNewAnnotated(interp, TclTypeSumRoot(tp), (int) k,
			tp->fields[k].literal);
		Tcl_SetObjResult(interp, TclAnnotCarryNotes(objv[2], nv));
		return TCL_OK;
	    }
	    if (k < 0 || tp->fields[k].type == NULL) {
		ERR(interp, "VARIANT", "type variant: %s has no variant \"%s\""
			"%s", tp->name, Tcl_GetString(objv[3]),
			(k >= 0 || SumLiteralIndex(tp, objv[3]) >= 0)
			? " (a literal of it is its own value: write it)" : "");
		return TCL_ERROR;
	    }
	    copy = Tcl_DuplicateObj(content);
	    Tcl_IncrRefCount(copy);
	    if (TclTypeComplete(interp, tp, copy, (int) k, NULL) != TCL_OK) {
		Tcl_DecrRefCount(copy);
		if (v >= 0 && v < tp->nfields && v != k
			&& TclTypeHasVariantRule(interp, tp, v, (int) k)) {
		    Tcl_AppendObjToObj(Tcl_GetObjResult(interp), Tcl_ObjPrintf(
			    " (to convert it, use type cast %s/%s)", tp->name,
			    Tcl_GetString(objv[3])));
		}
		return TCL_ERROR;
	    }
	    nv = TclNewAnnotated(interp, tp, (int) k, copy);
	    Tcl_DecrRefCount(copy);
	    if (nv == NULL) {
		return TCL_ERROR;
	    }
	    Tcl_SetObjResult(interp, TclAnnotCarryNotes(objv[2], nv));
	    return TCL_OK;
	}
	if (v < 0 || v >= tp->nfields) {
	    ERR(interp, "VARIANT", "type variant: no variant of %s",
		    tp->name);
	    return TCL_ERROR;
	}
	/* v18e : un littéral est une variante à valeur unique : son nom est
	 * sa valeur (M/auto) */
	Tcl_SetObjResult(interp, tp->fields[v].name != NULL
		? tp->fields[v].name : tp->fields[v].literal != NULL
		? tp->fields[v].literal : Tcl_NewWideIntObj(v));
	return TCL_OK;
    }
    ERR(interp, "SUBCMD", "bad subcommand \"%s\": must be def, alias, "
	    "call, canonic, cast, convert, debug, deref, eq, export, forget, get, include, is, literal, map, match, meta, ops, parse, proc, repeat, var, variant "
	    "or binary", sub);
    return TCL_ERROR;
}

/* Exports pour tclTypeGeneric.c. */

TclType *
TclTypesNewType(TypeData *d, TclTypeKind kind, const char *name)
{
    return NewType(d, kind, name);
}

int
TclTypesInhabited(const TclType *tp, const TclType **stack, int depth)
{
    return Inhabited(tp, stack, depth);
}

void
TclTypesCopyInto(TclType *into, const TclType *res)
{
    CopyInto(into, res);
}

int
TclTypesCheckNewName(Tcl_Interp *interp, TypeData *d, const char *name)
{
    return CheckNewName(interp, d, name);
}

/*
 * L'opérateur "is" de expr :   expr {z is Complex}
 *
 * ::tcl::mathop::is nom type. Le NOM est celui d'une variable (visible
 * depuis l'appelant). Vrai si
 *  - la variable est typée et son type déclaré est inclus dans TYPE (une
 *    variable {int}n est un int, un double, ... un number si défini) ;
 *  - la variable n'est pas typée, existe, et sa valeur est valide pour TYPE.
 * Une variable inexistante donne faux ; un type inconnu est une erreur.
 */

/*
 * "nom is cmd" : NOM est une commande Tcl (cherchée depuis l'espace de noms
 * courant puis le global). Si elle existe, elle devient appelable comme
 * fonction de expr : un alias ::tcl::mathfunc::<queue du nom> la désigne
 * (sauf si une fonction de ce nom existe déjà). Résultat : 1 si la commande
 * existe, 0 sinon.
 */

static int
IsCmdOp(Tcl_Interp *interp, Tcl_Obj *nameObj)
{
    Tcl_Command cmd = Tcl_FindCommand(interp, Tcl_GetString(nameObj), NULL, 0);
    int found = (cmd != NULL);

    if (found) {
	Tcl_Obj *full = Tcl_NewObj(), *alias;
	const char *fullName, *tail, *p;

	Tcl_GetCommandFullName(interp, cmd, full);
	Tcl_IncrRefCount(full);
	fullName = Tcl_GetString(full);
	tail = fullName;
	for (p = fullName; *p != '\0'; p++) {
	    if (p[0] == ':' && p[1] == ':') {
		tail = p + 2;
	    }
	}
	alias = Tcl_ObjPrintf("::tcl::mathfunc::%s", tail);
	Tcl_IncrRefCount(alias);
	if (Tcl_FindCommand(interp, Tcl_GetString(alias), NULL,
		TCL_GLOBAL_ONLY) == NULL) {
	    if (Tcl_CreateAlias(interp, Tcl_GetString(alias), interp,
		    fullName, 0, NULL) != TCL_OK) {
		Tcl_DecrRefCount(alias);
		Tcl_DecrRefCount(full);
		return TCL_ERROR;
	    }
	}
	Tcl_DecrRefCount(alias);
	Tcl_DecrRefCount(full);
    }
    Tcl_ResetResult(interp);
    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(found));
    return TCL_OK;
}

/*
 * v18d : ((a,b) = valeur) is T : le test porte sur la VALEUR affectée (une
 * affectation par tuple désigne plusieurs variables). Une valeur typée :
 * son type entre dans T (S/v : sa variante, sa charge) ; une valeur nue :
 * elle est valide pour T.
 */
static int
IsValueTest(Tcl_Interp *interp, Tcl_Obj *typeObj, Tcl_Obj *valueObj,
	int *resultPtr)
{
    TclType *want, *vt = NULL;
    Tcl_Obj *content = NULL;
    int vv = -1, result = 0, dv = -1;
    Tcl_Size tl;
    const char *tt;

    tt = Tcl_GetStringFromObj(typeObj, &tl);
    want = TclTypeParse(interp, tt, tl);
    if (want == NULL) {
	return TCL_ERROR;
    }
    if (TclAnnotInfo(valueObj, &content, &vt, &vv, NULL) == 1 && vt != NULL) {
	if (want->variantOf != NULL) {
	    TclType *root = want->variantOf;
	    int vi = (int) want->variantIdx;

	    result = (TclTypeSumRoot(vt) == root && vv == vi && (vt == want
		    || want->fields[vi].type == root->fields[vi].type
		    || TclTypeValidate(NULL, want, content, vi, NULL)
		    == TCL_OK));
	} else {
	    result = (vt == want || TypeIncludes(want, vt, 0));
	}
    } else {
	content = TCL_ANNOT_CONTENT(valueObj);
	result = (TclTypeValidate(NULL, want, content, -1, &dv) == TCL_OK);
    }
    *resultPtr = result;
    return TCL_OK;
}

static int
IsValueObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    int result = 0;
    (void) clientData;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 1, objv, "value type");
	return TCL_ERROR;
    }
    if (IsValueTest(interp, objv[2], objv[1], &result) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_ResetResult(interp);
    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(result));
    return TCL_OK;
}

static int
IsOpObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    TclType *want, *have;
    Tcl_Obj *canon = NULL, *value = NULL, *content;
    const char *typeText;
    Tcl_Size typeLen;
    int result = 0;
    (void) clientData;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 1, objv, "varName type");
	return TCL_ERROR;
    }
    typeText = Tcl_GetStringFromObj(objv[2], &typeLen);
    if (typeLen == 3 && memcmp(typeText, "cmd", 3) == 0) {
	return IsCmdOp(interp, objv[1]);
    }
    want = TclTypeParse(interp, typeText, typeLen);
    if (want == NULL) {
	return TCL_ERROR;
    }
    {
	/* v18e : à gauche, un nom de variable. Une variable qui n'existe
	 * pas : faux ; mais un texte qui est un type ([type get $r] is T,
	 * result/ok) est une confusion : une erreur qui le dit. */
	Tcl_Obj *cn = NULL, *val = NULL;
	int exists = 0;
	Tcl_Size nl;
	const char *nt = Tcl_GetStringFromObj(objv[1], &nl);

	if (TclVarRefCanon(interp, objv[1], &cn) == TCL_OK) {
	    Tcl_IncrRefCount(cn);
	    exists = TclVarRefType(interp, Tcl_GetString(cn)) != NULL
		    || TclVarRefGet(interp, Tcl_GetString(cn), &val) == TCL_OK;
	    Tcl_DecrRefCount(cn);
	}
	Tcl_ResetResult(interp);
	if (!exists && nl > 0) {
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
	    TclType *lt = TclTypeParse(interp, nt, nl);

	    Tcl_RestoreInterpState(interp, st);
	    if (lt != NULL) {
		ERR(interp, "ISNAME", "\"%s\" is a type, not a variable: the "
			"left of \"is\" names a variable (x is T), or assigns "
			"one ((r = value) is T)", nt);
		return TCL_ERROR;
	    }
	}
    }
    if (want->variantOf != NULL) {
	/* v18a, v18b : x is S/v, la variable vaut une valeur de S (ou de
	 * S/v), de variante v (charge restreinte comprise) */
	TclType *root = want->variantOf;
	int vi = (int) want->variantIdx, dv = -1;

	if (TclVarRefCanon(interp, objv[1], &canon) == TCL_OK) {
	    Tcl_IncrRefCount(canon);
	    if (TclVarRefGet(interp, Tcl_GetString(canon), &value)
		    == TCL_OK) {
		TclType *vt = NULL;
		int vv = -1;

		Tcl_IncrRefCount(value);
		if (TclAnnotInfo(value, &content, &vt, &vv, NULL) == 1
			&& vt != NULL) {
		    TclType *vr = vt->variantOf != NULL ? vt->variantOf : vt;

		    result = (vr == root && vv == vi && (vt == want
			    || want->fields[vi].type == root->fields[vi].type
			    || TclTypeValidate(NULL, want, content, vi, NULL)
			    == TCL_OK));
		} else {
		    content = TCL_ANNOT_CONTENT(value);
		    result = (TclTypeValidate(NULL, root, content, -1, &dv)
			    == TCL_OK && dv == vi && TclTypeValidate(NULL, want,
			    content, vi, NULL) == TCL_OK);
		}
		Tcl_DecrRefCount(value);
	    }
	    Tcl_DecrRefCount(canon);
	}
	Tcl_ResetResult(interp);
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(result));
	return TCL_OK;
    }
    if (TclVarRefCanon(interp, objv[1], &canon) != TCL_OK) {
	Tcl_ResetResult(interp);
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(0));
	return TCL_OK;
    }
    Tcl_IncrRefCount(canon);
    have = TclVarRefType(interp, Tcl_GetString(canon));
    if (have != NULL) {
	/* v18k : la même inclusion que type is : un mm n'est pas un kg,
	 * même tous deux d'int (TclTypeIncludes ne voyait que la structure) */
	result = (have == want || TypeIncludes(want, have, 0));
    } else if (TclVarRefGet(interp, Tcl_GetString(canon), &value) == TCL_OK) {
	Tcl_IncrRefCount(value);
	content = TCL_ANNOT_CONTENT(value);
	result = (TclTypeValidate(interp, want, content, -1, NULL) == TCL_OK);
	Tcl_DecrRefCount(value);
    }
    Tcl_DecrRefCount(canon);
    Tcl_ResetResult(interp);
    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(result));
    return TCL_OK;
}

/*
 * "z is T = valeur" dans expr : ::tcl::unsupported::declare nom type valeur
 * déclare la variable NOM de type TYPE (comme set {T}nom valeur) et lui
 * affecte VALEUR (validée). Le résultat est la valeur typée.
 */

/* La valeur typée d'une déclaration X is T = v : *typedPtr, sans
 * référence propre (la valeur elle-même quand elle est déjà de type T).
 * mayOwn : valueObj non partagée peut devenir le contenu (valeur de la pile
 * d'exécution, que seule la pile tient : la liste neuve de (a, b)). */
static int DeclareTypedTp(Tcl_Interp *interp, TclType *tp, Tcl_Obj *typeObj,
	Tcl_Obj *valueObj, int mayOwn, Tcl_Obj **typedPtr);

/* Un champ scalaire simple : int, double, string, sans représentation
 * binaire qui borne la valeur. */
static int
QuickScalarOk(const TclType *ft, Tcl_Obj *v)
{
    double d;

    if (ft == NULL || ft->binLink != NULL || ft->pred != NULL) {
	return 0;
    }
    switch (ft->kind) {
    case TCLT_DOUBLE:
	return Tcl_GetDoubleFromObj(NULL, v, &d) == TCL_OK;
    case TCLT_INT:
	return ft->bitWidth == 0 && ft->binKind != TCLBIN_UINT
		&& ft->binKind != TCLBIN_SINT && IsIntegerValue(v);
    case TCLT_STRING:
	return ft->binKind == TCLBIN_NONE && !TclIsAnnotated(v);
    default:
	return 0;
    }
}

/* v16s : un produit de scalaires simples donné par une liste nue d'autant
 * de valeurs que de champs : la valeur typée, ou NULL (cas général : le
 * message d'erreur, les défauts, les cases viennent du chemin ordinaire). */
/* Les valeurs d'une liste nue, champ par champ, pour un produit de
 * scalaires simples : *plainPtr reçoit la liste des contenus (nue, refcount
 * 0 ; la liste elle-même si aucun élément n'est annoté), ou NULL. Un
 * élément déjà typé du type du champ, sans note, est accepté. */
static Tcl_Obj *
ScalarProductPlain(TclType *tp, Tcl_Obj *valueObj)
{
    Tcl_Size n, i;
    Tcl_Obj **ev, *buf[16], **cv = buf, *res;
    int annotated = 0;

    if (tp->kind != TCLT_PRODUCT || tp->compactWanted || tp->binTag != NULL
	    || Tcl_ListObjGetElements(NULL, valueObj, &n, &ev) != TCL_OK
	    || n != tp->nfields || n == 0 || n > 16) {
	return NULL;
    }
    for (i = 0; i < n; i++) {
	const TclType *ft = tp->fields[i].type;
	Tcl_Obj *e = ev[i];

	if (TclIsAnnotated(e)) {
	    TclType *et = NULL;
	    Tcl_Obj *c = NULL;

	    if (TclAnnotInfo(e, &c, &et, NULL, NULL) != 1 || et != ft
		    || c == NULL || !TclAnnotIsSettled(e)
		    || ft->kind == TCLT_SUM) {
		return NULL;		/* v17z : une somme garde sa variante */
	    }
	    e = c;
	    annotated = 1;
	} else if (!QuickScalarOk(ft, e)) {
	    return NULL;
	}
	cv[i] = e;
    }
    res = annotated ? Tcl_NewListObj(n, cv) : valueObj;
    return res;
}

static Tcl_Obj *
ScalarProductQuick(Tcl_Interp *interp, TclType *tp, Tcl_Obj *valueObj)
{
    Tcl_Obj *plain = ScalarProductPlain(tp, valueObj), *copy;

    if (plain == NULL) {
	return NULL;
    }
    copy = (plain == valueObj) ? Tcl_DuplicateObj(valueObj) : plain;
    return TclNewAnnotatedOwn(copy, TclTypeRefFor(interp, tp, -1));
}

static int
DeclareTyped(Tcl_Interp *interp, Tcl_Obj *typeObj, Tcl_Obj *valueObj,
	int mayOwn, Tcl_Obj **typedPtr)
{
    return DeclareTypedTp(interp, TclAnnotTypeOf(interp, typeObj), typeObj,
	    valueObj, mayOwn, typedPtr);
}

/* v16s : la même chose, le type déjà résolu (tp, peut être NULL). */
static int
DeclareTypedTp(Tcl_Interp *interp, TclType *tp, Tcl_Obj *typeObj,
	Tcl_Obj *valueObj, int mayOwn, Tcl_Obj **typedPtr)
{
    /* X is T = $x avec $x déjà de type T, sans note : la valeur telle
     * quelle (le cas courant des procédures typées : P is point = $p) */
    TclType *vt = NULL;
    Tcl_Size np = 1;

    if (tp != NULL && TclTypeIsAny(tp)) {
	/* v17e : any, un méta-type : l'argument tel quel, son état vérifié
	 * (après l'annotation de l'appel) */
	Tcl_Obj *sv = valueObj;

	if (TclIsAnnotated(valueObj)
		&& TclAnnotSettle(interp, valueObj, NULL, 0, &sv) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (TclTypeMetaCheck(interp, tp, sv) != TCL_OK) {
	    if (sv != valueObj) {
		TclDiscard(sv);
	    }
	    return TCL_ERROR;
	}
	*typedPtr = sv;
	return TCL_OK;
    }
    if (tp != NULL && TclAnnotInfo(valueObj, NULL, &vt, NULL, NULL) != 1) {
	vt = NULL;			/* v17d : seulement un type résolu */
    }
    if (tp != NULL && vt == tp) {
	if (TclAnnotIsSettled(valueObj)) {
	    np = 0;
	} else {
	    Tcl_Obj *pend = TclAnnotPending(valueObj);

	    Tcl_IncrRefCount(pend);
	    Tcl_ListObjLength(NULL, pend, &np);
	    Tcl_DecrRefCount(pend);
	}
    }
    if (np == 0) {
	*typedPtr = valueObj;
    } else if (tp != NULL && (tp->kind == TCLT_INT || tp->kind == TCLT_DOUBLE)
	    && !TclIsAnnotated(valueObj)
	    && !(tp->nominal && tp->under != NULL	/* v17d : sa validation */
		&& FindRule(GetData(interp), tp->under->name, tp->name))) {
	/* X is double = $x : un nombre n'a rien à compléter ; le contenu est
	 * partagé (une valeur est immuable), comme pour la lecture d'un champ.
	 * v16s : double et int simples vérifiés directement (ValidateG fait
	 * la même chose après ses cas généraux) ; le message vient de
	 * TclTypeValidate. */
	double dv;
	int quick = (tp->binLink == NULL && tp->pred == NULL)
		&& (tp->kind == TCLT_DOUBLE
		? Tcl_GetDoubleFromObj(NULL, valueObj, &dv) == TCL_OK
		: (tp->bitWidth == 0 && tp->binKind != TCLBIN_UINT
		    && tp->binKind != TCLBIN_SINT
		    && IsIntegerValue(valueObj)));

	if (!quick && TclTypeValidate(interp, tp, valueObj, -1, NULL)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
	*typedPtr = TclNewAnnotatedShared(interp, tp, -1, valueObj);
    } else if (tp != NULL && !TclIsAnnotated(valueObj)
	    && (*typedPtr = ScalarProductQuick(interp, tp, valueObj)) != NULL) {
	/* v16s : un produit de scalaires donné en liste ({1 2} pour un
	 * point) : ses champs vérifiés un à un, sans le validateur général */
    } else if (tp != NULL && !TclIsAnnotated(valueObj)) {
	/* X is T = (a, b) : une valeur sans annotation, construite
	 * directement (ce que ferait le résolveur du constructeur) */
	Tcl_Obj *copy;
	int variant = -1;
	const TclType *kt = tp;
	Tcl_Size dummy;

	while (kt->under != NULL && kt->kind != TCLT_LIST
		&& kt->kind != TCLT_PRODUCT && kt->kind != TCLT_DICT) {
	    kt = kt->under;
	}
	if (kt->kind == TCLT_LIST || kt->kind == TCLT_PRODUCT) {
	    /* v16q : la source devient une liste une fois pour toutes (comme
	     * pour un argument classique) : la copie garde la liste, au lieu
	     * de relire la chaîne à chaque appel */
	    (void) Tcl_ListObjLength(NULL, valueObj, &dummy);
	} else if (kt->kind == TCLT_DICT) {
	    (void) Tcl_DictObjSize(NULL, valueObj, &dummy);
	}
	copy = (mayOwn && !Tcl_IsShared(valueObj))
		? valueObj : Tcl_DuplicateObj(valueObj);

	Tcl_IncrRefCount(copy);
	if (TclTypeCompleteBare(interp, tp, copy, -1, &variant) != TCL_OK) {
	    Tcl_DecrRefCount(copy);
	    return TCL_ERROR;
	}
	/* la copie (ou la valeur de la pile) devient le contenu : pas de
	 * seconde copie */
	*typedPtr = TclNewAnnotatedOwn(copy, TclTypeRefFor(interp, tp, variant));
	Tcl_DecrRefCount(copy);
    } else if (tp != NULL && vt != NULL && vt != tp
	    && !TclTypeIsPlainString(tp) && !TclTypeIsAny(tp)) {
	/*
	 * v17d : une valeur typée d'un autre type, sans annotation en
	 * attente : un argument n'est pas un cast (ANNOTATIONS § 5.6).
	 * L'élargissement et la variante passent ; une règle ou une
	 * conversion intégrée s'écrit à l'appel : f {int}$x.
	 */
	Tcl_Obj *r = NULL, *sv = valueObj;
	TclType *st = vt;
	int rc;

	if (!TclAnnotIsSettled(valueObj)) {
	    /* f {int}$x : l'annotation de l'appel (un cast écrit) d'abord */
	    if (TclAnnotSettle(interp, valueObj, NULL, 0, &sv) != TCL_OK) {
		return TCL_ERROR;
	    }
	    if (TclAnnotInfo(sv, NULL, &st, NULL, NULL) != 1) {
		st = NULL;
	    }
	    if (st == NULL || st == tp) {
		/* plus rien de typé à refuser : le chemin ordinaire */
		Tcl_IncrRefCount(sv);
		rc = TclAnnotateValue(interp, typeObj, sv, typedPtr);
		Tcl_DecrRefCount(sv);
		return rc;
	    }
	}
	Tcl_IncrRefCount(sv);
	rc = TclTypeCastImplicit(interp, sv, tp, &r);
	if (rc == TCL_OK && r == sv) {
	    r = Tcl_DuplicateObj(sv);
	}
	Tcl_DecrRefCount(sv);
	vt = st;

	if (rc == TCL_CONTINUE && vt != NULL && vt->kind == TCLT_SUM) {
	    /* le message du cast, plus parlant (« lire sa valeur par son
	     * chemin ») ; un cast qui réussirait reste refusé */
	    Tcl_Obj *tmp = NULL;

	    if (TclTypeCast(interp, valueObj, tp, &tmp) != TCL_OK) {
		return TCL_ERROR;
	    }
	    if (tmp != NULL && tmp != valueObj) {
		TclDiscard(tmp);
	    }
	}
	if (rc == TCL_CONTINUE) {
	    ERR(interp, "MISMATCH", "type mismatch: expected %s but got %s "
		    "(use an explicit cast)", tp->name, vt->name);
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "MISMATCH", (char *) NULL);
	    return TCL_ERROR;
	}
	if (rc != TCL_OK) {
	    return TCL_ERROR;
	}
	*typedPtr = r;
    } else if (TclAnnotateValue(interp, typeObj, valueObj, typedPtr) != TCL_OK) {
	return TCL_ERROR;
    }
    return TCL_OK;
}

static int
DeclareObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *typed = NULL, *res;
    (void) clientData;

    if (objc != 4) {
	Tcl_WrongNumArgs(interp, 1, objv, "varName type value");
	return TCL_ERROR;
    }
    if (DeclareTyped(interp, objv[2], objv[3], 0, &typed) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(typed);
    res = TclTypedVarDeclare(interp, objv[1], typed);
    if (res == NULL) {
	Tcl_DecrRefCount(typed);
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);	/* la valeur rangée, résolue */
    Tcl_DecrRefCount(typed);
    return TCL_OK;
}

/*
 * Instruction declareLocal (X is T = v compilé dans une procédure, X
 * variable locale) : comme ::tcl::unsupported::declare, sans appel de
 * commande ni recherche de la variable par son nom. Rend la valeur rangée
 * AVEC une référence pour l'appelant (une trace d'écriture peut défaire la
 * variable), NULL en cas d'erreur (message dans l'interpréteur).
 */
Tcl_Obj *
TclTypedDeclareLocal(Tcl_Interp *interp, Var *varPtr, Tcl_Obj *nameObj,
	Tcl_Obj *typeObj, Tcl_Obj *valueObj)
{
    Tcl_Obj *typed = NULL, *res;

    if (DeclareTyped(interp, typeObj, valueObj, 1, &typed) != TCL_OK) {
	return NULL;
    }
    Tcl_IncrRefCount(typed);
    res = TclTypedVarDeclareVar(interp, varPtr, NULL, nameObj, typed);
    if (res != NULL) {
	Tcl_IncrRefCount(res);
    }
    Tcl_DecrRefCount(typed);
    return res;
}

/* Contenu PROFOND : les éléments annotés des collections et des produits
 * (valeurs décodées, list.T) deviennent bruts eux aussi ; une chaîne n'est
 * jamais redécoupée. Objet neuf ou partagé, sans référence propre. */
static Tcl_Obj *
DeepContent(Tcl_Obj *obj)
{
    Tcl_Obj *content = NULL, **elv, *res;
    TclType *tp = NULL;
    Tcl_Size n, i;
    int composite = 0;

    if (TclAnnotInfo(obj, &content, &tp, NULL, NULL) == 1 && content != NULL) {
	composite = (tp->kind == TCLT_LIST || tp->kind == TCLT_DICT
		|| tp->kind == TCLT_PRODUCT || tp->kind == TCLT_SUM);
	obj = content;
	if (TclIsCompact(obj)) {
	    /* une copie (le tampon est partagé) : ce que le script fera du
	     * contenu ne défait pas la forme compacte de la valeur */
	    return Tcl_DuplicateObj(obj);
	}
    } else {
	composite = TclHasInternalRep(obj, &tclListType);
    }
    if (!composite || !TclHasInternalRep(obj, &tclListType)
	    || Tcl_ListObjGetElements(NULL, obj, &n, &elv) != TCL_OK) {
	return obj;
    }
    for (i = 0; i < n; i++) {
	if (TclIsAnnotated(elv[i]) || TclHasInternalRep(elv[i], &tclListType)) {
	    break;
	}
    }
    if (i == n) {
	return obj;			/* rien d'annoté dedans */
    }
    {
	/* la liste n'est refaite que si un élément change vraiment (une
	 * liste imbriquée sans annotation reste telle quelle) */
	Tcl_Obj *first = NULL;
	Tcl_Size j;

	for (; i < n; i++) {
	    first = DeepContent(elv[i]);
	    if (first != elv[i]) {
		break;
	    }
	}
	if (i == n) {
	    return obj;
	}
	res = Tcl_NewListObj(n, NULL);
	for (j = 0; j < i; j++) {
	    Tcl_ListObjAppendElement(NULL, res, elv[j]);
	}
	Tcl_ListObjAppendElement(NULL, res, first);
	for (j = i + 1; j < n; j++) {
	    Tcl_ListObjAppendElement(NULL, res, DeepContent(elv[j]));
	}
    }
    return res;
}

/*
 * Caractéristiques de la machine, telles que les voit le compilateur qui a
 * construit Tcl : l'alignement de chaque type fixe DANS UNE STRUCTURE
 * (offsetof sur {char c; T x;}), que tcl_platform ne donne pas (Linux i386 :
 * double et int64_t alignés sur 4). Sert au calcul de disposition des cases
 * (représentation compacte) et à "type c".
 */
/* Structures nommées : un type défini dans offsetof n'est pas portable. */
struct AbiI8 { char c; int8_t x; };
struct AbiI16 { char c; int16_t x; };
struct AbiI32 { char c; int32_t x; };
struct AbiI64 { char c; int64_t x; };
struct AbiF32 { char c; float x; };
struct AbiF64 { char c; double x; };
struct AbiPtr { char c; void *x; };
#define ABI_ALIGN(S) offsetof(struct S, x)

int
TclTypeAbiAlign(int isFloat, int bits)
{
    if (isFloat) {
	return bits == 32 ? (int) ABI_ALIGN(AbiF32) : (int) ABI_ALIGN(AbiF64);
    }
    switch (bits) {
    case 8:  return (int) ABI_ALIGN(AbiI8);
    case 16: return (int) ABI_ALIGN(AbiI16);
    case 32: return (int) ABI_ALIGN(AbiI32);
    case 64: return (int) ABI_ALIGN(AbiI64);
    case 0:  return (int) ABI_ALIGN(AbiPtr);	/* un pointeur */
    }
    return 1;
}

static int
AbiObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    static const struct { const char *n; int f, b, size; } t[] = {
	{"i8", 0, 8, 1}, {"i16", 0, 16, 2}, {"i32", 0, 32, 4},
	{"i64", 0, 64, 8}, {"f32", 1, 32, 4}, {"f64", 1, 64, 8},
	{"ptr", 0, 0, (int) sizeof(void *)}
    };
    Tcl_Obj *res = Tcl_NewDictObj(), *al = Tcl_NewDictObj();
    Tcl_Obj *sz = Tcl_NewDictObj();
    union { uint16_t u; unsigned char c[2]; } bo;
    size_t i;

    (void) clientData;
    if (objc != 1) {
	Tcl_WrongNumArgs(interp, 1, objv, "");
	return TCL_ERROR;
    }
    bo.u = 1;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
	Tcl_DictObjPut(NULL, al, Tcl_NewStringObj(t[i].n, -1),
		Tcl_NewIntObj(TclTypeAbiAlign(t[i].f, t[i].b)));
	Tcl_DictObjPut(NULL, sz, Tcl_NewStringObj(t[i].n, -1),
		Tcl_NewIntObj(t[i].size));
    }
    Tcl_DictObjPut(NULL, res, Tcl_NewStringObj("byteOrder", -1),
	    Tcl_NewStringObj(bo.c[0] ? "little" : "big", -1));
    Tcl_DictObjPut(NULL, res, Tcl_NewStringObj("pointer", -1),
	    Tcl_NewIntObj((int) sizeof(void *)));
    Tcl_DictObjPut(NULL, res, Tcl_NewStringObj("size", -1), sz);
    Tcl_DictObjPut(NULL, res, Tcl_NewStringObj("align", -1), al);
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

/* (a,b) = $v dans expr : le contenu d'une valeur annotée (ses champs pour un
 * produit), ou la valeur elle-même. */
static int
ContentObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *content = NULL;
    (void) clientData;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "value");
	return TCL_ERROR;
    }
    (void) content;
    Tcl_SetObjResult(interp, DeepContent(objv[1]));
    return TCL_OK;
}

/*
 * Instruction tupleAssign ("(a, (b, c), d) = v" dans expr) : le contenu
 * profond de v (comme ::tcl::unsupported::content), puis, pour chaque
 * chemin de PATHS ({0} {1 0} {1 1} {2}, établi à la compilation), le nom
 * au chemin dans NAMES reçoit l'élément au même chemin du contenu (un
 * élément absent donne "", comme lindex), dans l'ordre, comme le faisaient
 * listIndexImm et storeStk. Rend le contenu avec une référence pour
 * l'appelant, ou NULL (message dans l'interpréteur).
 */
static int
TupleIndex(Tcl_Interp *interp, Tcl_Obj *list, Tcl_Obj *const *pv,
	Tcl_Size np, Tcl_Obj **res)
{
    Tcl_Obj *cur = list, *held = NULL;
    Tcl_Size k;
    Tcl_WideInt idx;

    /* v18m : chaque niveau tenu. L'élément d'une liste en cases est un
     * objet neuf (sans référence) : les niveaux intermédiaires (les lignes
     * d'une matrice) n'étaient jamais libérés. Le résultat est rendu avec
     * une référence pour l'appelant. */
    for (k = 0; k < np; k++) {
	Tcl_Obj *e = NULL;

	if (Tcl_GetWideIntFromObj(interp, pv[k], &idx) != TCL_OK
		|| Tcl_ListObjIndex(interp, cur, (Tcl_Size) idx, &e) != TCL_OK) {
	    if (held != NULL) {
		Tcl_DecrRefCount(held);
	    }
	    return TCL_ERROR;
	}
	if (e == NULL) {
	    if (held != NULL) {
		Tcl_DecrRefCount(held);
	    }
	    *res = Tcl_NewObj();	/* absent : "" (les niveaux suivants
					 * aussi, comme listIndexImm) */
	    Tcl_IncrRefCount(*res);
	    return TCL_OK;
	}
	Tcl_IncrRefCount(e);
	if (held != NULL) {
	    Tcl_DecrRefCount(held);
	}
	held = e;
	cur = e;
    }
    if (held == NULL) {
	Tcl_IncrRefCount(cur);		/* (aucun niveau : la liste même) */
    }
    *res = cur;
    return TCL_OK;
}

Tcl_Obj *
TclTupleAssign(Tcl_Interp *interp, Tcl_Obj *names, Tcl_Obj *value,
	Tcl_Obj *paths)
{
    Tcl_Obj *content = DeepContent(value), **pv;
    Tcl_Size np, i;

    Tcl_IncrRefCount(content);
    if (Tcl_ListObjGetElements(interp, paths, &np, &pv) != TCL_OK) {
	goto error;
    }
    for (i = 0; i < np; i++) {
	/* chaque entrée : {LOCAL i0 i1 ...} ; LOCAL >= 0 : variable locale
	 * compilée (comme storeScalar), sinon le nom au même chemin dans
	 * NAMES (comme storeStk) */
	Tcl_Obj *name = NULL, *val = NULL, **ev;
	Tcl_Size ne;
	Tcl_WideInt lv;
	int ok;

	if (Tcl_ListObjGetElements(interp, pv[i], &ne, &ev) != TCL_OK
		|| ne < 2 || Tcl_GetWideIntFromObj(interp, ev[0], &lv) != TCL_OK) {
	    goto error;
	}
	Tcl_IncrRefCount(pv[i]);		/* ev reste valable */
	if (TupleIndex(interp, content, ev + 1, ne - 1, &val) != TCL_OK) {
	    Tcl_DecrRefCount(pv[i]);
	    goto error;
	}
	if (lv >= 0) {
	    Interp *iPtr = (Interp *) interp;
	    Var *varPtr = &iPtr->varFramePtr->compiledLocals[lv];

	    while (TclIsVarLink(varPtr)) {
		varPtr = varPtr->value.linkPtr;
	    }
	    ok = (TclPtrSetVarIdx(interp, varPtr, NULL, NULL, NULL, val,
		    TCL_LEAVE_ERR_MSG, (int) lv) != NULL);
	} else if (TupleIndex(interp, names, ev + 1, ne - 1, &name) != TCL_OK) {
	    ok = 0;
	} else {
	    ok = (Tcl_ObjSetVar2(interp, name, NULL, val, TCL_LEAVE_ERR_MSG)
		    != NULL);
	    Tcl_DecrRefCount(name);
	}
	Tcl_DecrRefCount(val);
	Tcl_DecrRefCount(pv[i]);
	if (!ok) {
	    goto error;
	}
    }
    return content;
  error:
    Tcl_DecrRefCount(content);
    return NULL;
}

/* tcl::unsupported::typesversion : la version du prototype compilée
 * (TCL_TYPES_VERSION, tclTypes.h ; aussi dans typeparse/VERSION). */
static int
TypesVersionObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    (void) clientData;
    if (objc != 1) {
	Tcl_WrongNumArgs(interp, 1, objv, "");
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, Tcl_NewStringObj(TCL_TYPES_VERSION, -1));
    return TCL_OK;
}

void
TclTypesInit(Tcl_Interp *interp)
{
    TypeData *d = (TypeData *) Tcl_Alloc(sizeof(TypeData));
    int isNew;

    memset(d, 0, sizeof(*d));
    {
	static size_t uids = 0;

	d->uid = ++uids;
	d->gen = 1;
    }
    d->refs = 1;
    Tcl_InitHashTable(&d->names, TCL_STRING_KEYS);
    Tcl_InitHashTable(&d->generics, TCL_STRING_KEYS);
    Tcl_InitHashTable(&d->instances, TCL_STRING_KEYS);
    Tcl_InitHashTable(&d->canon, TCL_STRING_KEYS);
    Tcl_InitHashTable(&d->parsed, TCL_STRING_KEYS);
    d->parsedGen = 0;
    Tcl_InitHashTable(&d->converts, TCL_STRING_KEYS);
    Tcl_InitHashTable(&d->derefs, TCL_ONE_WORD_KEYS);
    Tcl_InitHashTable(&d->lambdas, TCL_STRING_KEYS);
    d->tInt = Builtin(d, TCLT_INT, "int");
    d->tDouble = Builtin(d, TCLT_DOUBLE, "double");
    d->tString = Builtin(d, TCLT_STRING, "string");
    {
	/* v17z : inexact, un double arrondi depuis un entier (le cast
	 * l'accepte) ; un nominal de double, qui y entre */
	TclType *ix = Builtin(d, TCLT_DOUBLE, "inexact");

	ix->nominal = 1;
	ix->under = d->tDouble;
    }
    Builtin(d, TCLT_STRING, "any")->metaMask = TCL_META_ANY;
    Builtin(d, TCLT_STRING, "bare")->metaMask = TCL_META_BARE;	/* v17e */
    Builtin(d, TCLT_STRING, "typed")->metaMask = TCL_META_TYPED;
    Builtin(d, TCLT_STRING, "noted")->metaMask = TCL_META_NOTED;
    Builtin(d, TCLT_STRING, "typednoted")->metaMask = TCL_META_TYPED_NOTED;
    Builtin(d, TCLT_INT, "flag");		/* v16q : option sans valeur, 0/1 */
    d->tList = Builtin(d, TCLT_LIST, "list");
    d->tList->arity = -1;			/* liste extensible */
    d->tList->elem = d->tString;
    d->tDict = Builtin(d, TCLT_DICT, "dict");
    d->tDict->key = d->tDict->elem = d->tString;
    d->tVar = Builtin(d, TCLT_VAR, "var");
    d->tVar->elem = d->tString;
    /* at(EXPR).T : constructeur sans nom de type (voir tclTypeParse.c) */
    d->tAt = NewType(d, TCLT_LIST, "at");
    /* *(...).T : idem */
    d->tLink = NewType(d, TCLT_LIST, "*");
    /* "array" est réservé sans sémantique : entrée à valeur NULL. */
    Tcl_SetHashValue(Tcl_CreateHashEntry(&d->names, "array", &isNew), NULL);
    Tcl_SetAssocData(interp, "tclTypes", DeleteData, d);
    ((Interp *) interp)->typesData = d;
    d->interp = interp;
    d->opsGen = 1;
    Tcl_SetAssocData(interp, "tclTypesOps", NULL, (void *) &typesOpsApi);
    {
	int k;

	for (k = 0; k < tclBuiltinTypeSpecCount; k++) {
	    TclTypesRegisterOps(interp, &tclBuiltinTypeSpecs[k]);
	}
    }
    Tcl_CreateObjCommand2(interp, "type", TypeObjCmd, d, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::mathop::is", IsOpObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::isvalue",
	    IsValueObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::content", ContentObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::declare", DeclareObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::typesversion",
	    TypesVersionObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::mapreport",
	    MapReportObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::annotlost",
	    TclAnnotLostObjCmd, NULL, NULL);	/* v18k */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::exprprofile",
	    TclExprProfileObjCmd, NULL, NULL);	/* v18l */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::scriptprofile",
	    ScriptProfileObjCmd, NULL, NULL);	/* v18l */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::pathprofile",
	    TclPathProfileObjCmd, NULL, NULL);	/* v18m */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::storage",
	    StorageObjCmd, NULL, NULL);	/* v18m */
    Tcl_CreateObjCommand2(interp, "::tcl::expr::parse", ExprParseObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::expr::format", ExprFormatObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::expr::literal", ExprLiteralObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::straight",
	    StraightObjCmd, NULL, NULL);	/* v18m */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::vecfor",
	    VecForObjCmd, NULL, NULL);	/* v18m */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::typeprofile",
	    TclTypeProfileObjCmd, NULL, NULL);	/* v18m */
    TclAnnotLostInit(interp);
    {
	/*
	 * v17z : num, le nombre, intégré : une union de ses représentations
	 * (num/int, num/double), lue comme expr lit un nombre.
	 */
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
	Tcl_HashEntry *hPtr;

	(void) Tcl_EvalEx(interp, "::type def ::num {{int}int | {double}double}",
		-1, TCL_EVAL_GLOBAL);
	Tcl_RestoreInterpState(interp, st);
	hPtr = Tcl_FindHashEntry(&d->names, "::num");
	if (hPtr == NULL) {
	    hPtr = Tcl_FindHashEntry(&d->names, "num");
	}
	if (hPtr != NULL && Tcl_GetHashValue(hPtr) != NULL) {
	    ((TclType *) Tcl_GetHashValue(hPtr))->reserved = 1;
	}
    }
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::vecloop",
	    VecLoopObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::veclast",
	    VecLastObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::abi", AbiObjCmd,
	    NULL, NULL);
    TclCompactInit(interp);
    Tcl_CreateObjCommand2(interp, "::tcl::mathfunc::popcount", PopcountCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::mathfunc::bitlen", BitlenCmd,
	    NULL, NULL);
    /* bitarray(n, ordre, boutisme) : type paramétré prédéfini. Le corps n'est
     * que "int" (le commentaire nomme les paramètres) ; la largeur, l'ordre
     * et le boutisme sont posés par l'instanciation (tclTypeGeneric.c).
     * Les autres types binaires, int(u,16,be), double(32,le) et
     * string(utf-8,8), sont construits par TclTypesBinaryType. */
    {
	static const char spec[] = "bitarray({int}n, {string}ord = lsb0, "
		"{string}e = auto)";

	if (TclTypesDefineGeneric(NULL, d, spec, (Tcl_Size) strlen(spec),
		"int # n ord e", 13, 0) == TCL_OK) {
	    TclTypesMarkBits(d, "bitarray", 1);
	}
    }
    TclAnnotInit(interp);
}

/* --------------------------------------------------------------------
 * v16p : procédures typées.
 *
 *   proc {pt}decale {{pt}p; {double}dx ?= 0; {double}dy ?= 0} {...}
 *
 * La liste d'arguments est un type produit : chaque champ devient une
 * variable locale qui porte son contrat ; un défaut (?= v, ?= [cmd]) rend le
 * champ facultatif ; à l'appel, des arguments positionnels puis des
 * étiquettes ({dy:}3) ; un dernier champ {list.T}args reçoit le reste ; un
 * champ {var.T}n lie n à la variable de l'appelant (upvar automatique), dont
 * la valeur courante est vérifiée. L'annotation du nom donne le type de
 * retour : le résultat est casté au retour normal ; une étiquette ({/v})
 * choisit la variante d'une somme ; {T}$x sur un return n'est qu'une note
 * locale, qui expire avec la procédure.
 *
 * v16q : options et drapeaux. Un champ dont le nom commence par « - » est
 * une option, donnée au début de l'appel (jusqu'au premier mot qui n'est pas
 * une option, ou « -- ») ; la variable locale perd le « - » ; un préfixe
 * unique suffit (-dec pour -decreasing).
 *   {flag}-decreasing           drapeau : la locale vaut 1 ou 0
 *   {int}-index ?= -1           option à valeur : -index 2
 *   {"ascii", "dictionary", {string}command}-mode ?= ascii
 *                               options exclusives (une somme) : -ascii,
 *                               -dictionary, -command cmd (ou -mode ascii) ;
 *                               la locale mode reçoit le nom de la variante,
 *                               la locale command sa valeur ; une variante
 *                               produit {{string}cmd; {int}-depth ?= 1}command
 *                               prend ses champs sans « - » à la suite de
 *                               l'option, et ses champs « -x » sont des
 *                               options qui dépendent d'elle
 *   {triopts}-o                 un groupe : les champs du produit triopts
 *                               sont les options (-decreasing, -index...),
 *                               la locale o est une valeur de triopts
 * -------------------------------------------------------------------- */

enum { OPT_NONE = 0, OPT_SCALAR, OPT_EXCL, OPT_GROUP };

typedef struct TypedArg {
    Tcl_Obj *name;		/* nom du champ, tel qu'écrit (-index) */
    Tcl_Obj *local;		/* la variable locale (index) */
    Tcl_Obj *typeText;		/* texte du type (DeclareTyped) */
    Tcl_Obj *defval;		/* ?= v */
    Tcl_Obj *defcmd;		/* ?= [cmd] : évalué dans la procédure */
    int isVar;			/* {var.T} : upvar */
    Tcl_Obj *varElem;		/* T de var.T, ou NULL */
    TclType *tp;		/* le type du champ (messages, défaut) */
    int allDefault;		/* produit dont tous les champs ont un défaut :
				 * l'argument absent prend ces défauts */
    int optKind;		/* OPT_* (v16q) */
    int isFlag;			/* OPT_SCALAR : {flag}-x */
    TclType *sub;		/* OPT_EXCL : la somme ; OPT_GROUP : le
				 * produit */
    Tcl_Obj *cache[2];		/* OPT_SCALAR : la valeur typée du défaut (ou
				 * 0) et de 1 (drapeau donné), partagées */
    size_t cacheGen;		/* génération des types de ce cache */
    TclType *ctp;		/* v16s : le type du champ, résolu (typeText) */
    size_t ctpGen;		/* ... pour cette génération des types */
    Tcl_Size lidx;		/* v16s : l'indice de la locale compilée (à
				 * vérifier par son nom), ou -1 */
    Tcl_Obj *lname;		/* ... et l'objet nom vu à cet indice (une
				 * référence : l'égalité des pointeurs suffit) */
    Tcl_Size group;		/* v16y : {T}nom... : mots par répétition (les
				 * champs d'un produit, sinon 1) ; 0 : pas
				 * variadique */
    int vmin;			/* ... au moins une répétition (sans ?=) */
} TypedArg;

/* Un mot d'option reconnu à l'appel. */
typedef struct OptEntry {
    Tcl_Obj *opt;		/* "-ascii" */
    Tcl_Size arg;		/* le champ de la signature */
    Tcl_Size variant;		/* EXCL : la variante ; GROUP : la variante du
				 * champ somme, sinon -1 */
    Tcl_Size gfield;		/* GROUP : le champ du produit, sinon -1 */
    Tcl_Size dep;		/* EXCL : champ « -x » de la variante produit
				 * (option dépendante), sinon -1 */
    int nvals;			/* mots pris après l'option */
    int byName;			/* -mode ascii : la valeur nomme la variante */
    int isFlag;
} OptEntry;

typedef struct TclTypedSig {
    size_t refCount;
    Tcl_Size n;			/* -1 : liste d'arguments classique */
    TypedArg *a;
    int rest;			/* le dernier champ est {list...}args */
    Tcl_Size npos;		/* champs positionnels (sans le reste) */
    Tcl_Size *pos;		/* leurs indices */
    Tcl_Size nopts;		/* mots d'option */
    OptEntry *opts;
    Tcl_Obj *optList;		/* -a, -b or -c (messages) */
    Tcl_Obj *argsText;		/* la signature, canonique */
    Tcl_Obj *retText;		/* le type de retour, ou NULL */
    int unfold;			/* v16r : {*}T (1, une liste), {**}T (2, un
				 * dict) : le résultat est rendu déplié */
    TclType *retTp;		/* v16s : retText résolu ... */
    size_t retGen;		/* ... pour cette génération des types */
    Tcl_Obj *usage;		/* p ?dx? ?dy? */
    Tcl_Obj **locals;		/* v16s : les noms des locales des champs */
    Tcl_Size vpos;		/* v16y : le champ variadique {T}nom...,
				 * indice dans pos[], ou -1 */
    void *slp;			/* v18m : le programme en ligne droite du
				 * corps (SLProg), ou NULL */
    int slBusy;			/* v18m : en cours de compilation (un appel
				 * récursif n'est pas développé) */
} TclTypedSig;

static Tcl_Obj *
TypeTextObj(const TclType *tp, int top)
{
    Tcl_DString ds;
    Tcl_Obj *o;

    Tcl_DStringInit(&ds);
    DefText(tp, top, &ds);
    o = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    Tcl_IncrRefCount(o);
    return o;
}


/*
 * v17c : type canonic ?-notes? VALEUR, type parse TEXTE.
 *
 * La forme canonique d'une valeur typée : {T}contenu, ou {T@n1,n2}contenu
 * avec ses notes (un ensemble : triées, sans doublon, séparées par des
 * virgules ; dans une note, tout caractère ASCII hors lettres, chiffres, _
 * et . s'écrit %XX). T est le texte du type (son nom s'il est nommé, sans
 * la variante : une somme étiquetée la porte dans son contenu, une union la
 * lit dans le sien). Le contenu est le texte canonique, reconstruit selon
 * le type (listes, dicts, produits, sommes) et mis en forme d'un élément de
 * liste. Une valeur seulement notée s'écrit {@notes}contenu. Avec -notes :
 * T@notes, sans le contenu. type parse relit {…}contenu.
 */


/*
 * v17e : type meta VALEUR. La variante du méta-type (une énumération
 * "bare", "typed", "noted", "typednoted" : type variant la lit), notée de
 * ce qu'on sait du type : le type résolu d'une valeur typée ; pour une
 * valeur nue, sa représentation (le nom de son Tcl_ObjType, tel qu'il est :
 * int, list, dict, bytearray, cmdName...), aucune pour une chaîne pure.
 * La représentation est celle du moment, dans ce Tcl.
 */
static int
TypeMetaCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    static const char metaDef[] =
	    "\"bare\", \"typed\", \"noted\", \"typednoted\"";
    TclType *mt, *vt = NULL;
    TclMeta m;
    Tcl_Obj *v, *res, *note = NULL;
    int variant;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "value");
	return TCL_ERROR;
    }
    v = objv[2];
    m = TclAnnotMeta(v);
    mt = TclTypeParse(interp, metaDef, (Tcl_Size) strlen(metaDef));
    if (mt == NULL) {
	return TCL_ERROR;
    }
    variant = (m == TCL_META_BARE) ? 0 : (m == TCL_META_TYPED) ? 1
	    : (m == TCL_META_NOTED) ? 2 : 3;
    {
	Tcl_Obj *mn = Tcl_NewStringObj(TclMetaName(m), TCL_AUTO_LENGTH);

	Tcl_IncrRefCount(mn);		/* (TclNewAnnotated la copie) */
	res = TclNewAnnotated(interp, mt, variant, mn);
	Tcl_DecrRefCount(mn);
    }
    if (res == NULL) {
	return TCL_ERROR;
    }
    if (TclAnnotInfo(v, NULL, &vt, NULL, NULL) == 1 && vt != NULL) {
	note = TypeTextObj(vt, 0);	/* compte 1 */
    } else if (m == TCL_META_BARE && v->typePtr != NULL) {
	note = Tcl_NewStringObj(v->typePtr->name, TCL_AUTO_LENGTH);
	Tcl_IncrRefCount(note);
    }
    if (note != NULL) {
	Tcl_Obj *w = TclAnnotAddNote(res, note);

	Tcl_DecrRefCount(note);
	TclDiscard(res);
	res = w;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

/* Le texte canonique du contenu v selon tp (compte 0, ou v lui-même).
 * flags : TCL_CANON_* (v18k : DEEP, les éléments écrivent leurs notes et,
 * sous any, leur type ; TYPE, les étiquettes des variantes). */
static Tcl_Obj *CanonElem(const TclType *et, Tcl_Obj *e, int depth,
	int flags);

static Tcl_Obj *
CanonContent(const TclType *tp, int variant, Tcl_Obj *v, int depth,
	int flags)
{
    Tcl_Size n, i;
    Tcl_Obj **ev, *res, *e;
    int ev0Variant = -1, ownVariant = 0;

    if (TclIsAnnotated(v)) {
	TclType *et = NULL;

	if (TclAnnotInfo(v, NULL, &et, &ev0Variant, NULL) != 1 || et == NULL
		|| tp == NULL || TclTypeSumRoot(et) != TclTypeSumRoot(tp)) {
	    ev0Variant = -1;		/* (v18e : S/v compte comme S) */
	}
	v = TCL_ANNOT_CONTENT(v);
    }
    if (tp == NULL || depth > 64 || TclTypeIsAny(tp)) {
	return v;
    }
    switch (tp->kind) {
    case TCLT_LIST:
    case TCLT_DICT:
	if (tp->binDyn != NULL || TclIsCompact(v)
		|| Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK) {
	    return v;			/* les cases s'écrivent déjà canoniques */
	}
	res = Tcl_NewListObj(n, NULL);
	for (i = 0; i < n; i++) {
	    if (tp->kind == TCLT_DICT && (i % 2) == 0) {
		e = ev[i];
		if (TclIsAnnotated(e)) {
		    e = TCL_ANNOT_CONTENT(e);
		}
	    } else {
		e = CanonElem(tp->elem, ev[i], depth + 1, flags);
	    }
	    Tcl_ListObjAppendElement(NULL, res, e);
	}
	return res;
    case TCLT_PRODUCT:
	if (TclIsCompact(v)
		|| Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK
		|| n != tp->nfields) {
	    return v;
	}
	res = Tcl_NewListObj(n, NULL);
	for (i = 0; i < n; i++) {
	    e = CanonElem(tp->fields[i].type, ev[i], depth + 1, flags);
	    Tcl_ListObjAppendElement(NULL, res, e);
	}
	return res;
    case TCLT_SUM:
	if (tp->binTag != NULL) {
	    return v;
	}
	if (TclSumTagged(tp)) {
	    Tcl_Obj *payload = NULL, *pair[2];

	    variant = TclSumDecode(tp, v, &payload);
	    if (variant < 0 || variant >= (int) tp->nfields
		    || tp->fields[variant].type == NULL || payload == NULL
		    || Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK
		    || n != 2) {
		return v;		/* un littéral : lui-même */
	    }
	    e = CanonContent(tp->fields[variant].type, -1, payload, depth + 1,
		    flags);
	    pair[0] = ev[0];
	    pair[1] = e;
	    return Tcl_NewListObj(2, pair);
	}
	ownVariant = (ev0Variant >= 0);
	if (variant < 0 && ev0Variant >= 0) {
	    variant = ev0Variant;	/* l'élément garde sa variante */
	}
	if (variant < 0) {
	    TclTypeValidate(NULL, tp, v, -1, &variant);
	}
	if (variant >= 0 && variant < (int) tp->nfields
		&& tp->fields[variant].type == NULL && ownVariant && depth > 1
		&& tp->fields[variant].literal != NULL
		&& (flags & TCL_CANON_TYPE)) {
	    /* v18e : un littéral dans une charge, sa variante gardée :
	     * {/none}none (la chaîne d'étiquettes du niveau au-dessus le
	     * reprend : {/m/none}none) ; un littéral qui n'est pas un nom
	     * reste sa valeur */
	    const char *lt = Tcl_GetString(tp->fields[variant].literal), *q;

	    for (q = lt; *q != '\0' && TclTypeIsNameChar(*q); q++) {
	    }
	    if (*q == '\0' && q > lt) {
		Tcl_Obj *one = Tcl_NewListObj(1, &v), *lab;

		Tcl_IncrRefCount(one);
		lab = Tcl_ObjPrintf("{/%s}%s", lt, Tcl_GetString(one));
		Tcl_DecrRefCount(one);
		return lab;
	    }
	}
	if (variant < 0 || variant >= (int) tp->nfields
		|| tp->fields[variant].type == NULL) {
	    return v;
	}
	e = CanonContent(tp->fields[variant].type, -1, v, depth + 1, flags);
	if (depth > 0 && tp->fields[variant].name != NULL
		&& (flags & TCL_CANON_TYPE)) {
	    /* v17z : dans une structure, l'étiquette quand la chaîne ne dit
	     * pas la variante : {s:}5 */
	    int dv = -1;

	    TclType *pt = NULL;
	    int nested = (TclAnnotInfo(v, NULL, &pt, NULL, NULL) == 1
		    && pt != NULL && pt->kind == TCLT_SUM)
		    || (ownVariant && depth > 1);	/* dans une charge */

	    Tcl_IncrRefCount(e);
	    /* v18e : une charge qui est elle-même une valeur d'une somme
	     * (sa variante gardée) s'écrit toujours avec sa chaîne
	     * d'étiquettes ; une étiquette dans e aussi */
	    if (nested || (Tcl_GetString(e)[0] == '{'
		    && Tcl_GetString(e)[1] == '/')
		    || TclTypeValidate(NULL, tp, e, -1, &dv) != TCL_OK
		    || dv != variant) {
		Tcl_Obj *one = Tcl_NewListObj(1, &e), *lab;
		const char *et = Tcl_GetString(e), *cl;

		Tcl_IncrRefCount(one);
		if (et[0] == '{' && et[1] == '/' && (cl = strchr(et, '}'))
			!= NULL && memchr(et + 1, '{', cl - et - 1) == NULL) {
		    /* v18e : la charge, elle-même étiquetée ({/celsius}1.0) :
		     * une chaîne d'étiquettes, {/some/celsius}1.0 */
		    lab = Tcl_ObjPrintf("{/%s%.*s",
			    Tcl_GetString(tp->fields[variant].name),
			    (int) (cl - et - 1), et + 1);
		    Tcl_AppendToObj(lab, cl, -1);
		} else
		lab = Tcl_ObjPrintf("{/%s}%s",
			Tcl_GetString(tp->fields[variant].name),
			Tcl_GetString(one));
		Tcl_DecrRefCount(one);
		Tcl_DecrRefCount(e);
		return lab;
	    }
	    e->refCount--;		/* (rendu sans référence) */
	}
	return e;
    case TCLT_INT:
    case TCLT_DOUBLE:
	e = TclTypeNormalizeContent((TclType *) tp, v);
	return (e != NULL) ? e : v;	/* un élément seulement noté */
    default:
	return v;
    }
}

static void
CanonNote(const char *s, Tcl_DString *ds)
{
    const unsigned char *p;
    char buf[4];

    for (p = (const unsigned char *) s; *p; p++) {
	if (isalnum(*p) || *p == '_' || *p == '.' || *p >= 0x80) {
	    Tcl_DStringAppend(ds, (const char *) p, 1);
	} else {
	    snprintf(buf, sizeof(buf), "%%%02X", *p);
	    Tcl_DStringAppend(ds, buf, 3);
	}
    }
}

static int
CanonNoteCmp(const void *a, const void *b)
{
    return strcmp(Tcl_GetString(*(Tcl_Obj *const *) a),
	    Tcl_GetString(*(Tcl_Obj *const *) b));
}

/*
 * v18k : les notes de val en texte canonique (triées, sans doublon, codées
 * %XX), ajoutées à ds ; rend leur nombre.
 */
static Tcl_Size
AppendCanonNotes(Tcl_Interp *interp, Tcl_Obj *val, Tcl_DString *ds)
{
    Tcl_Obj *notes = TclAnnotNoteList(interp, val), **nv, **sorted;
    Tcl_Size nn = 0, i, k = 0;

    Tcl_IncrRefCount(notes);
    Tcl_ListObjGetElements(NULL, notes, &nn, &nv);
    if (nn > 0) {
	sorted = (Tcl_Obj **) Tcl_Alloc(nn * sizeof(Tcl_Obj *));
	memcpy(sorted, nv, nn * sizeof(Tcl_Obj *));
	qsort(sorted, nn, sizeof(Tcl_Obj *), CanonNoteCmp);
	for (i = 0; i < nn; i++) {
	    if (i > 0 && strcmp(Tcl_GetString(sorted[i]),
		    Tcl_GetString(sorted[i - 1])) == 0) {
		continue;		/* un ensemble */
	    }
	    if (k++ > 0) {
		Tcl_DStringAppend(ds, ",", 1);
	    }
	    CanonNote(Tcl_GetString(sorted[i]), ds);
	}
	Tcl_Free(sorted);
    }
    Tcl_DecrRefCount(notes);
    return k;
}

/*
 * v18k : un texte de la forme d'un préfixe d'élément : {P}reste, P sans
 * accolade, reste collé (ni vide ni blanc). Une liste valide n'a jamais
 * cette forme (une accolade fermante y est suivie d'un blanc) ; un
 * scalaire, si : il est écrit {}texte (échappé). *closePtr : la '}'.
 */
static int
CanonPrefixForm(const char *t, const char **closePtr)
{
    const char *c;

    if (t[0] != '{') {
	return 0;
    }
    for (c = t + 1; *c != '\0' && *c != '}'; c++) {
	if (*c == '{' || *c == '\\') {
	    return 0;
	}
    }
    if (*c != '}' || c[1] == '\0' || isspace((unsigned char) c[1])) {
	return 0;
    }
    if (closePtr != NULL) {
	*closePtr = c;
    }
    return 1;
}

/* v18k : ajoute à ds le texte t comme UN élément de liste. */
static void
AppendListWord(Tcl_DString *ds, const char *t)
{
    Tcl_Obj *one = Tcl_NewStringObj(t, TCL_AUTO_LENGTH);
    Tcl_Obj *l = Tcl_NewListObj(1, &one);

    Tcl_IncrRefCount(l);
    Tcl_DStringAppend(ds, Tcl_GetString(l), TCL_AUTO_LENGTH);
    Tcl_DecrRefCount(l);
}

/*
 * v18k : le texte canonique de l'élément e d'une structure dont les
 * éléments sont de type et. Sans DEEP : son contenu (comme avant). Avec
 * DEEP : ce que la structure ne dit pas, en préfixe : ses notes ({@n}5),
 * son propre type sous any ({mm}3, {mm@n}3), les notes d'une variante
 * étiquetée ({/celsius@n}1.0) ; un scalaire qui aurait la forme d'un
 * préfixe s'écrit {}texte. Compte 0, ou e lui-même.
 */
static Tcl_Obj *
CanonElem(const TclType *et, Tcl_Obj *e, int depth, int flags)
{
    TclType *own = NULL, *eff;
    int ownVar = -1, isLabel;
    Tcl_Obj *s, *res;
    Tcl_DString nd, ds;
    Tcl_Size nn = 0;
    const char *st;

    if (!(flags & TCL_CANON_DEEP)) {
	return CanonContent(et, -1, e, depth, flags);
    }
    Tcl_DStringInit(&nd);
    if (TclIsAnnotated(e)) {
	TclType *t = NULL;
	int k = TclAnnotInfo(e, NULL, &t, &ownVar, NULL);

	if ((flags & TCL_CANON_TYPE) && k == 1 && t != NULL
		&& (et == NULL || TclTypeIsAny(et)) && !TclTypeIsAny(t)) {
	    own = t;
	}
	if (flags & TCL_CANON_NOTES) {
	    nn = AppendCanonNotes(NULL, e, &nd);
	}
    }
    eff = (own != NULL) ? own : (TclType *) et;
    s = CanonContent(eff, (own != NULL) ? ownVar : -1, e, depth, flags);
    Tcl_IncrRefCount(s);
    st = Tcl_GetString(s);
    isLabel = (eff != NULL && eff->kind == TCLT_SUM && st[0] == '{'
	    && st[1] == '/' && CanonPrefixForm(st, NULL));
    Tcl_DStringInit(&ds);
    if (!isLabel && CanonPrefixForm(st, NULL)) {
	/* un scalaire qui se lirait comme un préfixe : {}texte */
	Tcl_DStringAppend(&ds, "{}", 2);
	AppendListWord(&ds, st);
	Tcl_DecrRefCount(s);
	s = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
	Tcl_IncrRefCount(s);
	Tcl_DStringSetLength(&ds, 0);
	st = Tcl_GetString(s);
    }
    if (own == NULL && nn == 0) {
	Tcl_DStringFree(&ds);
	Tcl_DStringFree(&nd);
	s->refCount--;			/* (rendu sans référence) */
	return s;
    }
    if (isLabel && own == NULL) {
	/* {/celsius}1.0 noté : {/celsius@n}1.0 */
	const char *c = strchr(st, '}');

	Tcl_DStringAppend(&ds, st, c - st);
	Tcl_DStringAppend(&ds, "@", 1);
	Tcl_DStringAppend(&ds, Tcl_DStringValue(&nd), Tcl_DStringLength(&nd));
	Tcl_DStringAppend(&ds, c, TCL_AUTO_LENGTH);
    } else {
	Tcl_DStringAppend(&ds, "{", 1);
	if (own != NULL) {
	    Tcl_Obj *tt = TypeTextObj(own, 0);

	    Tcl_DStringAppend(&ds, Tcl_GetString(tt), TCL_AUTO_LENGTH);
	    Tcl_DecrRefCount(tt);
	}
	if (nn > 0) {
	    Tcl_DStringAppend(&ds, "@", 1);
	    Tcl_DStringAppend(&ds, Tcl_DStringValue(&nd),
		    Tcl_DStringLength(&nd));
	}
	Tcl_DStringAppend(&ds, "}", 1);
	AppendListWord(&ds, st);
    }
    res = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    Tcl_DStringFree(&nd);
    Tcl_DecrRefCount(s);
    return res;
}

/*
 * v18k (API) : le texte canonique de v selon flags (TCL_CANON_*). VALUE
 * seul : la chaîne ordinaire ; sans VALUE : le préfixe seul (TYPE : le
 * type, NOTES : les notes, les deux : T@N) ; avec VALUE et TYPE ou NOTES :
 * {T@N}contenu, DEEP : aussi les éléments. Compte 0 ; NULL : erreur.
 */
static Tcl_Obj *CanonList(Tcl_Interp *interp, Tcl_Obj *val, int flags);

Tcl_Obj *
TclTypeCanonicObj(Tcl_Interp *interp, Tcl_Obj *val, int flags)
{
    int variant = -1, kind;
    Tcl_Obj *content = NULL, *tt, *c, *res;
    TclType *tp = NULL;
    Tcl_Size nn;
    Tcl_DString ds, nd;
    int wantT = (flags & TCL_CANON_TYPE) != 0;
    int wantN = (flags & TCL_CANON_NOTES) != 0;
    int wantV = (flags & TCL_CANON_VALUE) != 0;

    if (flags & TCL_CANON_LIST) {
	return CanonList(interp, val, flags);
    }
    if (TclIsAnnotated(val)) {
	/* le mot reçu est réglé d'abord : type canonic {int@a}$x (v17f) */
	Tcl_Obj *sv = NULL;

	if (TclAnnotSettle(interp, val, NULL, TCLA_SETTLE_CAST, &sv)
		!= TCL_OK) {
	    return NULL;
	}
	val = sv;
    }
    Tcl_IncrRefCount(val);
    if (wantV && !wantT && !wantN) {
	/* la valeur seule : la chaîne ordinaire, à toute profondeur */
	res = Tcl_NewStringObj(Tcl_GetString(val), TCL_AUTO_LENGTH);
	Tcl_DecrRefCount(val);
	return res;
    }
    kind = TclAnnotInfo(val, &content, &tp, &variant, NULL);
    if ((kind != 1 || tp == NULL) && (flags & TCL_CANON_DEEP)) {
	/* v18k : une liste sans type dont des éléments sont annotés (list
	 * {@a}1 2) s'écrit {list} : sinon ses éléments perdraient leurs
	 * notes (une valeur nue est sa chaîne) */
	Tcl_Obj *c0 = TclIsAnnotated(val) ? TCL_ANNOT_CONTENT(val) : val, **ev;
	Tcl_Size n0, i0;

	if (!TclIsCompact(c0) && TclHasInternalRep(c0, &tclListType)
		&& TclListObjGetElements(NULL, c0, &n0, &ev) == TCL_OK) {
	    for (i0 = 0; i0 < n0 && !TclIsAnnotated(ev[i0]); i0++) {
	    }
	    if (i0 < n0) {
		tp = TclTypeParse(interp, "list", 4);
		kind = 1;
		content = c0;
		variant = -1;
	    }
	}
    }
    Tcl_DStringInit(&nd);
    nn = wantN ? AppendCanonNotes(interp, val, &nd) : 0;
    if ((kind != 1 || tp == NULL) && nn == 0) {
	/* v17e : une valeur nue, {bare}texte (type parse la relit nue) */
	Tcl_DStringFree(&nd);
	content = TclIsAnnotated(val) ? TCL_ANNOT_CONTENT(val) : val;
	if (!wantV) {
	    res = wantT ? Tcl_NewStringObj("bare", 4) : Tcl_NewObj();
	} else {
	    Tcl_DStringInit(&ds);
	    Tcl_DStringAppend(&ds, wantT ? "{bare}" : "{}", TCL_AUTO_LENGTH);
	    AppendListWord(&ds, Tcl_GetString(content));
	    res = Tcl_NewStringObj(Tcl_DStringValue(&ds),
		    Tcl_DStringLength(&ds));
	    Tcl_DStringFree(&ds);
	}
	Tcl_DecrRefCount(val);
	return res;
    }
    if (kind != 1 || tp == NULL) {
	tp = NULL;
	content = TclIsAnnotated(val) ? TCL_ANNOT_CONTENT(val) : val;
    }
    Tcl_DStringInit(&ds);
    if (wantV) {
	Tcl_DStringAppend(&ds, "{", 1);
    }
    if (tp != NULL && !wantT && wantV && (flags & TCL_CANON_DEEP)
	    && (tp->kind == TCLT_LIST || tp->kind == TCLT_DICT
	    || tp->kind == TCLT_PRODUCT)) {
	/* v18k : sans les types, une structure s'écrit {list} ou {dict}
	 * (connus de tous) : ses éléments préfixés restent lisibles */
	Tcl_DStringAppend(&ds, tp->kind == TCLT_DICT ? "dict" : "list", 4);
    }
    if (tp != NULL && wantT) {
	Tcl_Obj *chain = Tcl_NewObj();

	tt = TypeTextObj(tp, 0);
	Tcl_DStringAppend(&ds, Tcl_GetString(tt), TCL_AUTO_LENGTH);
	Tcl_DecrRefCount(tt);
	Tcl_IncrRefCount(chain);
	if (tp->kind == TCLT_SUM && variant >= 0 && variant < tp->nfields) {
	    /* v18b : la charge garde sa variante (mesure/some/celsius) : la
	     * chaîne ne la dit pas, le texte du type l'écrit */
	    TclAppendPayloadChain(chain, tp, variant, content);
	}
	if (Tcl_GetCharLength(chain) > 0) {
	    if (tp->variantOf == NULL) {
		Tcl_DStringAppend(&ds, "/", 1);
		TclTypeAppendMemberName(&ds, MemberName(tp, variant));
	    }
	    Tcl_DStringAppend(&ds, Tcl_GetString(chain), TCL_AUTO_LENGTH);
	} else if (tp->kind == TCLT_SUM && !TclSumTagged(tp)
		&& tp->binTag == NULL
		&& tp->variantOf == NULL
		&& variant >= 0 && variant < tp->nfields
		&& tp->fields[variant].name != NULL
		&& tp->fields[variant].type != NULL) {
	    /* v17z : la variante, quand la chaîne ne la dit pas : {S/s}5 */
	    int dv = -1;
	    Tcl_Obj *cc = CanonContent(tp, variant, content, 0, flags);

	    Tcl_IncrRefCount(cc);
	    if (TclTypeValidate(NULL, tp, cc, -1, &dv) != TCL_OK
		    || dv != variant) {
		Tcl_DStringAppend(&ds, "/", 1);
		Tcl_DStringAppend(&ds, Tcl_GetString(
			tp->fields[variant].name), TCL_AUTO_LENGTH);
	    }
	    Tcl_DecrRefCount(cc);
	}
	Tcl_DecrRefCount(chain);
    }
    if (nn > 0) {
	if (wantT || wantV) {
	    Tcl_DStringAppend(&ds, "@", 1);
	}
	Tcl_DStringAppend(&ds, Tcl_DStringValue(&nd), Tcl_DStringLength(&nd));
    }
    Tcl_DStringFree(&nd);
    if (wantV) {
	Tcl_DStringAppend(&ds, "}", 1);
	/* (sans TYPE : les étiquettes et les types des éléments sont
	 * omis, leurs notes restent) */
	c = CanonContent(tp, variant, content, 0, flags);
	Tcl_IncrRefCount(c);
	AppendListWord(&ds, Tcl_GetString(c));
	Tcl_DecrRefCount(c);
    }
    res = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
    Tcl_DecrRefCount(val);
    return res;
}

static int TypeParseCore(Tcl_Interp *interp, Tcl_Obj *textObj,
	TclType *ctx, int flags, int depth0);

/*
 * v18k : le texte canonique {P}mot coupé : *prefix (P), *word (le mot, sa
 * citation de liste retirée). 0 : pas de cette forme.
 */
static int
CanonSplitTop(const char *text, Tcl_Size len, Tcl_Obj **prefixPtr,
	Tcl_Obj **wordPtr)
{
    Tcl_Size i, close = -1, nc;
    int depth = 0;
    Tcl_Obj *rest, **cv;

    if (len < 2 || text[0] != '{') {
	return 0;
    }
    for (i = 0; i < len; i++) {
	if (text[i] == '\\' && i + 1 < len) {
	    i++;
	} else if (text[i] == '{') {
	    depth++;
	} else if (text[i] == '}' && --depth == 0) {
	    close = i;
	    break;
	}
    }
    if (close < 0) {
	return 0;
    }
    rest = Tcl_NewStringObj(text + close + 1, len - close - 1);
    Tcl_IncrRefCount(rest);
    if (Tcl_ListObjGetElements(NULL, rest, &nc, &cv) != TCL_OK || nc != 1) {
	Tcl_DecrRefCount(rest);
	return 0;
    }
    *wordPtr = Tcl_DuplicateObj(cv[0]);
    Tcl_DecrRefCount(rest);
    *prefixPtr = Tcl_NewStringObj(text + 1, close - 1);
    return 1;
}

/* v18k : la liste des parties demandées, dans l'ordre type notes valeur. */
static Tcl_Obj *
PartsList(int flags, Tcl_Obj *t, Tcl_Obj *n, Tcl_Obj *v)
{
    Tcl_Obj *res = Tcl_NewListObj(0, NULL);

    if (!(flags & (TCL_CANON_TYPE | TCL_CANON_NOTES | TCL_CANON_VALUE))) {
	flags |= TCL_CANON_TYPE | TCL_CANON_NOTES | TCL_CANON_VALUE;
    }
    Tcl_IncrRefCount(t);
    Tcl_IncrRefCount(n);
    Tcl_IncrRefCount(v);
    if (flags & TCL_CANON_TYPE) {
	Tcl_ListObjAppendElement(NULL, res, t);
    }
    if (flags & TCL_CANON_NOTES) {
	Tcl_ListObjAppendElement(NULL, res, n);
    }
    if (flags & TCL_CANON_VALUE) {
	Tcl_ListObjAppendElement(NULL, res, v);
    }
    Tcl_DecrRefCount(t);
    Tcl_DecrRefCount(n);
    Tcl_DecrRefCount(v);
    return res;
}

/*
 * v18k : type canonic -list : {type notes valeur}. Le type : son texte
 * (vide pour une valeur nue) ; les notes : la forme de note get ; la
 * valeur : la chaîne ordinaire (avec DEEP : le contenu canonique, les
 * éléments préfixés).
 */
static Tcl_Obj *
CanonList(Tcl_Interp *interp, Tcl_Obj *val, int flags)
{
    Tcl_Obj *t, *n, *v, *full, *pre = NULL, *word = NULL, *res;
    const char *ts;
    TclType *tp = NULL;

    if (TclIsAnnotated(val)) {
	Tcl_Obj *sv = NULL;

	if (TclAnnotSettle(interp, val, NULL, TCLA_SETTLE_CAST, &sv)
		!= TCL_OK) {
	    return NULL;
	}
	val = sv;
    }
    Tcl_IncrRefCount(val);
    t = TclTypeCanonicObj(interp, val, TCL_CANON_TYPE);
    if (t == NULL) {
	Tcl_DecrRefCount(val);
	return NULL;
    }
    ts = Tcl_GetString(t);
    if (strcmp(ts, "bare") == 0 && (TclAnnotInfo(val, NULL, &tp, NULL,
	    NULL) != 1 || tp == NULL)) {
	Tcl_BounceRefCount(t);
	t = Tcl_NewObj();
    }
    n = TclAnnotNotesText(val);
    if (flags & TCL_CANON_DEEP) {
	full = TclTypeCanonicObj(interp, val, TCL_CANON_ALL);
	if (full == NULL) {
	    Tcl_BounceRefCount(t);
	    Tcl_BounceRefCount(n);
	    Tcl_DecrRefCount(val);
	    return NULL;
	}
	Tcl_IncrRefCount(full);
	if (CanonSplitTop(Tcl_GetString(full), full->length, &pre, &word)) {
	    Tcl_BounceRefCount(pre);
	    v = word;
	} else {
	    v = Tcl_NewStringObj(Tcl_GetString(val), TCL_AUTO_LENGTH);
	}
	Tcl_DecrRefCount(full);
    } else {
	v = Tcl_NewStringObj(Tcl_GetString(val), TCL_AUTO_LENGTH);
    }
    res = PartsList(flags, t, n, v);
    Tcl_DecrRefCount(val);
    return res;
}

/*
 * v18k : type parse -list : un texte canonique coupé en {type notes
 * valeur}, par la syntaxe seule (le type peut être inconnu). Le type : le
 * texte écrit (vide pour {bare} ou {}) ; les notes : la forme de note get ;
 * la valeur : la chaîne ordinaire (avec DEEP : le contenu tel qu'écrit).
 */
static int
ParseList(Tcl_Interp *interp, Tcl_Obj *text, int flags, Tcl_Obj **resPtr)
{
    Tcl_Size len;
    const char *s = Tcl_GetStringFromObj(text, &len), *ps, *at;
    Tcl_Obj *pre, *word, *t, *n, *v, *probe, *nv;
    Tcl_DString ds;

    if (!CanonSplitTop(s, len, &pre, &word)) {
	ERR(interp, "PARSE", "type parse: \"%s\" is not {TYPE}content, "
		"{TYPE@notes}content or {@notes}content", s);
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(pre);
    Tcl_IncrRefCount(word);
    ps = Tcl_GetString(pre);
    at = strrchr(ps, '@');
    t = Tcl_NewStringObj(ps, at != NULL ? at - ps : TCL_AUTO_LENGTH);
    if (strcmp(Tcl_GetString(t), "bare") == 0) {
	Tcl_BounceRefCount(t);
	t = Tcl_NewObj();
    }
    if (at != NULL) {
	/* les notes, décodées par le lecteur commun : {@notes}{} */
	Tcl_DStringInit(&ds);
	Tcl_DStringAppend(&ds, "{", 1);
	Tcl_DStringAppend(&ds, at, TCL_AUTO_LENGTH);
	Tcl_DStringAppend(&ds, "}{}", 3);
	probe = Tcl_NewStringObj(Tcl_DStringValue(&ds),
		Tcl_DStringLength(&ds));
	Tcl_DStringFree(&ds);
	Tcl_IncrRefCount(probe);
	if (TypeParseCore(interp, probe, NULL, TCL_CANON_NOTES
		| TCL_CANON_VALUE, 0) != TCL_OK) {
	    Tcl_DecrRefCount(probe);
	    Tcl_BounceRefCount(t);
	    Tcl_DecrRefCount(pre);
	    Tcl_DecrRefCount(word);
	    return TCL_ERROR;
	}
	Tcl_DecrRefCount(probe);
	nv = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(nv);
	Tcl_ResetResult(interp);
	n = TclAnnotNotesText(nv);
	Tcl_DecrRefCount(nv);
    } else {
	n = Tcl_NewObj();
    }
    if (flags & TCL_CANON_DEEP) {
	v = word;
	Tcl_IncrRefCount(v);
    } else if (TclTypeParseCanonic(interp, text, 0, &v) == TCL_OK) {
	Tcl_IncrRefCount(v);		/* la chaîne ordinaire (sans types :
					 * jamais d'erreur de type) */
    } else {
	Tcl_ResetResult(interp);
	v = word;
	Tcl_IncrRefCount(v);
    }
    *resPtr = PartsList(flags, t, n, v);
    Tcl_DecrRefCount(v);
    Tcl_DecrRefCount(pre);
    Tcl_DecrRefCount(word);
    return TCL_OK;
}

/* v18k : -type -notes -value -deep ; rien : tout, en profondeur. */
static int
CanonFlagsFrom(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[],
	const char *cmd, int *flagsPtr)
{
    static const char *const opts[] = {
	"-deep", "-list", "-notes", "-type", "-value", NULL
    };
    static const int bits[] = {
	TCL_CANON_DEEP, TCL_CANON_LIST, TCL_CANON_NOTES, TCL_CANON_TYPE,
	TCL_CANON_VALUE
    };
    Tcl_Size i;
    int flags = 0, idx;

    for (i = 2; i < objc - 1; i++) {
	if (Tcl_GetIndexFromObj(interp, objv[i], opts, "option", 0, &idx)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
	flags |= bits[idx];
    }
    if (objc < 3) {
	Tcl_WrongNumArgs(interp, 2, objv, cmd);
	return TCL_ERROR;
    }
    /* -list seul : les trois parties, sans DEEP (la valeur ordinaire) */
    *flagsPtr = (flags == TCL_CANON_LIST) ? (flags | TCL_CANON_TYPE
	    | TCL_CANON_NOTES | TCL_CANON_VALUE)
	    : (flags == 0) ? TCL_CANON_ALL : flags;
    return TCL_OK;
}

static int
TypeCanonicCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    int flags;
    Tcl_Obj *res;

    if (CanonFlagsFrom(interp, objc, objv,
	    "?-type? ?-notes? ?-value? ?-deep? ?-list? value", &flags) != TCL_OK) {
	return TCL_ERROR;
    }
    res = TclTypeCanonicObj(interp, objv[objc - 1], flags);
    if (res == NULL) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

static int
HexVal(int c)
{
    return (c >= '0' && c <= '9') ? c - '0' : (c >= 'A' && c <= 'F')
	    ? c - 'A' + 10 : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

/*
 * v17z : type parse relit les étiquettes que type canonic écrit dans une
 * structure ({s:}5, élément d'une list.S) : l'élément devient une valeur
 * annotée de sa variante. Rend un objet neuf, ou NULL si rien ne change.
 */
static Tcl_Obj *ParseElem(Tcl_Interp *interp, TclType *et, Tcl_Obj *ev,
	int depth, int *errPtr, int flags);

static Tcl_Obj *
ParseLabels(Tcl_Interp *interp, TclType *tp, Tcl_Obj *v, int depth,
	int *errPtr, int flags)
{
    Tcl_Size n, i;
    Tcl_Obj **ev, *res = NULL, *e;

    if (tp == NULL || depth > 64 || *errPtr) {
	return NULL;
    }
    switch (tp->kind) {
    case TCLT_LIST:
    case TCLT_DICT:
    case TCLT_PRODUCT:
	if (tp->binDyn != NULL
		|| Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK
		|| (tp->kind == TCLT_PRODUCT && n != tp->nfields)) {
	    return NULL;
	}
	for (i = 0; i < n; i++) {
	    TclType *et = (tp->kind == TCLT_PRODUCT) ? tp->fields[i].type
		    : (tp->kind == TCLT_DICT && (i % 2) == 0) ? NULL : tp->elem;

	    e = (tp->kind == TCLT_DICT && (i % 2) == 0)
		    ? NULL		/* une clé reste son texte */
		    : ParseElem(interp, et, ev[i], depth + 1, errPtr, flags);
	    if (*errPtr) {
		if (res != NULL) {
		    TclDiscard(res);
		}
		return NULL;
	    }
	    if (e != NULL && res == NULL) {
		res = Tcl_NewListObj(n, ev);
	    }
	    if (e != NULL) {
		Tcl_ListObjReplace(NULL, res, i, 1, 1, &e);
	    }
	}
	return res;
    case TCLT_SUM: {
	const char *t = Tcl_GetString(v), *c;
	Tcl_Size idx;
	Tcl_Obj *pl, **pv, *inner;
	Tcl_Size np;

	if (tp->binTag != NULL || t[0] != '{' || t[1] != '/'
		|| (c = strchr(t, '}')) == NULL
		|| (strchr(t + 1, '{') != NULL && strchr(t + 1, '{') < c)) {
	    return NULL;
	}
	{
	    /* {/v}charge (v18a) ; {/v/w}charge (v18e) : la suite de la chaîne
	     * étiquette la charge, relue dans le type de la variante */
	    const char *sl = (const char *) memchr(t + 2, '/', c - t - 2);
	    Tcl_Obj *nm = Tcl_NewStringObj(t + 2, (sl != NULL ? sl : c) - t
		    - 2);

	    Tcl_IncrRefCount(nm);
	    idx = TclTypeFieldIndex(tp, Tcl_GetString(nm));
	    if (idx < 0) {
		idx = SumLiteralIndex(tp, nm);
	    }
	    Tcl_DecrRefCount(nm);
	    if (sl != NULL && idx >= 0 && tp->fields[idx].type != NULL) {
		Tcl_Obj *one, *rest;

		pl = Tcl_NewStringObj(c + 1, TCL_AUTO_LENGTH);
		Tcl_IncrRefCount(pl);
		if (Tcl_ListObjGetElements(NULL, pl, &np, &pv) != TCL_OK
			|| np != 1) {
		    Tcl_DecrRefCount(pl);
		    return NULL;
		}
		one = Tcl_NewListObj(1, pv);
		Tcl_IncrRefCount(one);
		rest = Tcl_ObjPrintf("{%.*s}%s", (int) (c - sl), sl,
			Tcl_GetString(one));
		Tcl_DecrRefCount(one);
		Tcl_DecrRefCount(pl);
		Tcl_IncrRefCount(rest);
		e = ParseLabels(interp, tp->fields[idx].type, rest, depth + 1,
			errPtr, flags);
		Tcl_DecrRefCount(rest);
		if (e == NULL || *errPtr) {
		    if (e != NULL) {
			Tcl_BounceRefCount(e);
		    }
		    if (!*errPtr) {
			ERR(interp, "PARSE", "type parse: bad label chain in "
				"\"%s\"", t);
			*errPtr = 1;
		    }
		    return NULL;
		}
		inner = e;
		Tcl_IncrRefCount(inner);
		goto haveInner;
	    }
	}
	if (idx < 0) {
	    return NULL;
	}
	pl = Tcl_NewStringObj(c + 1, TCL_AUTO_LENGTH);
	Tcl_IncrRefCount(pl);
	if (Tcl_ListObjGetElements(NULL, pl, &np, &pv) != TCL_OK
		|| np != 1) {
	    Tcl_DecrRefCount(pl);
	    return NULL;
	}
	inner = Tcl_DuplicateObj(pv[0]);
	Tcl_DecrRefCount(pl);
	Tcl_IncrRefCount(inner);
	if (tp->fields[idx].type != NULL) {
	    e = ParseLabels(interp, tp->fields[idx].type, inner, depth + 1,
		    errPtr, flags);
	    if (e != NULL) {
		Tcl_DecrRefCount(inner);
		inner = e;
		Tcl_IncrRefCount(inner);
	    }
	}
      haveInner:
	if (*errPtr || TclTypeComplete(interp, tp, inner, (int) idx, NULL)
		!= TCL_OK) {
	    *errPtr = 1;
	    Tcl_DecrRefCount(inner);
	    return NULL;
	}
	res = TclNewAnnotated(interp, tp, (int) idx, inner);
	Tcl_DecrRefCount(inner);
	return res;
    }
    default:
	return NULL;
    }
}

static int TypeParseCore(Tcl_Interp *interp, Tcl_Obj *textObj,
	TclType *ctx, int flags, int depth0);

/*
 * v18k : un élément d'une structure, écrit par CanonElem : {T@n}x, {@n}x,
 * {/v@n}x, {}texte (un scalaire échappé), ou sans préfixe. Rend un objet
 * neuf (compte 0), ou NULL si l'élément reste tel quel.
 */
static Tcl_Obj *
ParseElem(Tcl_Interp *interp, TclType *et, Tcl_Obj *ev, int depth,
	int *errPtr, int flags)
{
    const char *t = Tcl_GetString(ev), *c, *at;
    Tcl_Obj *txt, *res;

    if (*errPtr) {
	return NULL;
    }
    if (!(flags & TCL_CANON_DEEP) || !CanonPrefixForm(t, &c)) {
	return ParseLabels(interp, et, ev, depth, errPtr, flags);
    }
    if (c == t + 1) {
	/* {}texte : un scalaire, tel quel */
	Tcl_Obj *rest = Tcl_NewStringObj(c + 1, TCL_AUTO_LENGTH), **pv;
	Tcl_Size np;

	Tcl_IncrRefCount(rest);
	if (Tcl_ListObjGetElements(NULL, rest, &np, &pv) != TCL_OK
		|| np != 1) {
	    Tcl_DecrRefCount(rest);
	    return NULL;
	}
	res = Tcl_DuplicateObj(pv[0]);
	Tcl_DecrRefCount(rest);
	return res;
    }
    if (t[1] == '/') {
	Tcl_DString ds, in;

	at = (const char *) memchr(t, '@', c - t);
	if (at == NULL) {
	    return ParseLabels(interp, et, ev, depth, errPtr, flags);
	}
	/* {/v@n}x : les notes {@n} d'une valeur {/v}x */
	Tcl_DStringInit(&ds);
	Tcl_DStringInit(&in);
	Tcl_DStringAppend(&ds, "{", 1);
	Tcl_DStringAppend(&ds, at, c - at);
	Tcl_DStringAppend(&ds, "}", 1);
	Tcl_DStringAppend(&in, t, at - t);
	Tcl_DStringAppend(&in, c, TCL_AUTO_LENGTH);
	AppendListWord(&ds, Tcl_DStringValue(&in));
	txt = Tcl_NewStringObj(Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
	Tcl_DStringFree(&ds);
	Tcl_DStringFree(&in);
    } else {
	txt = ev;
    }
    Tcl_IncrRefCount(txt);
    if (TypeParseCore(interp, txt, et, flags, depth) != TCL_OK) {
	Tcl_DecrRefCount(txt);
	*errPtr = 1;
	return NULL;
    }
    Tcl_DecrRefCount(txt);
    res = Tcl_GetObjResult(interp);
    Tcl_IncrRefCount(res);
    Tcl_ResetResult(interp);
    res->refCount--;			/* (rendu sans référence) */
    return res;
}

/*
 * v18k : v sans ses types (keepT 0) ou sans ses notes (keepN 0), à toute
 * profondeur (les éléments d'une liste relue). Objet neuf, ou v.
 */
static Tcl_Obj *
StripDeep(Tcl_Interp *interp, Tcl_Obj *v, int keepT, int keepN, int depth)
{
    Tcl_Obj *content = TclIsAnnotated(v) ? TCL_ANNOT_CONTENT(v) : v;
    Tcl_Obj *c2 = content, **ev, *nl = NULL, *res;
    Tcl_Size n, i;
    TclType *tp = NULL;
    int variant = -1;

    if (depth < 64 && !TclIsCompact(content)
	    && TclHasInternalRep(content, &tclListType)
	    && TclListObjGetElements(NULL, content, &n, &ev) == TCL_OK) {
	for (i = 0; i < n; i++) {
	    Tcl_Obj *e = StripDeep(interp, ev[i], keepT, keepN, depth + 1);

	    if (e != ev[i]) {
		if (nl == NULL) {
		    nl = Tcl_NewListObj(n, ev);
		}
		Tcl_ListObjReplace(NULL, nl, i, 1, 1, &e);
	    }
	}
	if (nl != NULL) {
	    c2 = nl;
	}
    }
    if (!TclIsAnnotated(v)) {
	return c2;
    }
    if (keepT && TclAnnotInfo(v, NULL, &tp, &variant, NULL) == 1
	    && tp != NULL) {
	if (c2 == content && keepN) {
	    return v;
	}
	Tcl_IncrRefCount(c2);
	res = TclNewAnnotated(interp, tp, variant, c2);
	Tcl_DecrRefCount(c2);
	if (res == NULL) {
	    Tcl_ResetResult(interp);
	    return v;
	}
	return keepN ? TclAnnotCarryNotes(v, res) : res;
    }
    return keepN ? TclAnnotCarryNotes(v, c2) : c2;
}

/*
 * v18k (API) : relit un texte canonique. flags : ce que la valeur rendue
 * garde (TCL_CANON_TYPE, TCL_CANON_NOTES ; ni l'un ni l'autre : la chaîne
 * ordinaire). Sans TYPE, un type inconnu n'est pas une erreur. Les notes
 * lues sont des données (v18h). *resPtr : compte 0.
 */
int
TclTypeParseCanonic(Tcl_Interp *interp, Tcl_Obj *text, int flags,
	Tcl_Obj **resPtr)
{
    Tcl_Obj *res, *r;
    int keepT = (flags & TCL_CANON_TYPE) != 0;
    int keepN = (flags & TCL_CANON_NOTES) != 0;

    if (flags & TCL_CANON_LIST) {
	return ParseList(interp, text, flags, resPtr);
    }
    flags |= TCL_CANON_DEEP | TCL_CANON_VALUE;
    if (TypeParseCore(interp, text, NULL, flags, 0) != TCL_OK) {
	return TCL_ERROR;
    }
    res = Tcl_GetObjResult(interp);
    Tcl_IncrRefCount(res);
    Tcl_ResetResult(interp);
    if (TclAnnotHasFresh(res)) {
	/* v18h : les notes lues dans un texte sont des données */
	TclAnnotExpire(interp, res);
    }
    if (!keepT && !keepN) {
	r = Tcl_NewStringObj(Tcl_GetString(res), TCL_AUTO_LENGTH);
    } else if (keepT && keepN) {
	r = res;
    } else {
	r = StripDeep(interp, res, keepT, keepN, 0);
    }
    Tcl_IncrRefCount(r);
    Tcl_DecrRefCount(res);
    r->refCount--;
    *resPtr = r;
    return TCL_OK;
}

static int
TypeParseCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    int flags;
    Tcl_Obj *res;

    if (CanonFlagsFrom(interp, objc, objv,
	    "?-type? ?-notes? ?-value? ?-deep? ?-list? text", &flags) != TCL_OK) {
	return TCL_ERROR;
    }
    if (TclTypeParseCanonic(interp, objv[objc - 1], flags, &res)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

/*
 * Le texte {T@notes}contenu (ou {@notes}, {}) : résultat dans interp.
 * v18k : ctx, le type des éléments de la structure qui le contient (un
 * élément {@n}5 d'une list.mm : son contenu relu en mm, sans type posé) ;
 * flags : sans TCL_CANON_TYPE, un type inconnu n'est pas une erreur (le
 * contenu est relu nu).
 */
static int
TypeParseCore(Tcl_Interp *interp, Tcl_Obj *textObj, TclType *ctx, int flags,
	int depth0)
{
    Tcl_Size len, i, close = -1, at = -1, nc;
    const char *text;
    int depth = 0, rc;
    Tcl_Obj *rest, **cv, *val, *pushed, *res = NULL, *hold = NULL;
    Tcl_Obj *noteTexts = NULL;

    text = Tcl_GetStringFromObj(textObj, &len);
    if (len < 2 || text[0] != '{') {
	goto bad;
    }
    for (i = 0; i < len; i++) {
	if (text[i] == '\\' && i + 1 < len) {
	    i++;
	} else if (text[i] == '{') {
	    depth++;
	} else if (text[i] == '}' && --depth == 0) {
	    close = i;
	    break;
	} else if (text[i] == '@' && depth == 1) {
	    at = i;			/* le dernier @ du premier niveau */
	}
    }
    if (close < 0) {
	goto bad;
    }
    rest = Tcl_NewStringObj(text + close + 1, len - close - 1);
    Tcl_IncrRefCount(rest);
    if (Tcl_ListObjGetElements(NULL, rest, &nc, &cv) != TCL_OK || nc != 1) {
	Tcl_DecrRefCount(rest);
	goto bad;
    }
    val = Tcl_DuplicateObj(cv[0]);	/* le contenu, sans le type */
    Tcl_DecrRefCount(rest);
    pushed = val;
    if ((at < 0 ? close : at) > 1) {
	/* le type d'abord : il doit exister, et le contenu y entrer */
	Tcl_Size tl = (at < 0 ? close : at) - 1;
	Tcl_Obj *typed = NULL, *lv;
	TclType *ptp = NULL;
	int perr = 0, pvar = -1;

	{
	    /* v17z : {S/v}charge, la variante d'une somme (v18b : un type de
	     * variante) */
	    Tcl_InterpState ist = Tcl_SaveInterpState(interp, TCL_OK);
	    TclType *st = TclTypeParse(interp, text + 1, tl);

	    Tcl_RestoreInterpState(interp, ist);
	    if (st != NULL && st->variantOf != NULL) {
		ptp = st;
		pvar = (int) st->variantIdx;
	    }
	}
	if (ptp == NULL && !(flags & TCL_CANON_TYPE)) {
	    /* v18k : sans les types, un type inconnu laisse le contenu nu */
	    Tcl_InterpState ist = Tcl_SaveInterpState(interp, TCL_OK);

	    ptp = TclTypeParse(interp, text + 1, tl);
	    Tcl_RestoreInterpState(interp, ist);
	    if (ptp == NULL) {
		goto untyped;
	    }
	}
	if (ptp == NULL && (ptp = TclTypeParse(interp, text + 1, tl)) == NULL) {
	    Tcl_BounceRefCount(val);
	    return TCL_ERROR;
	}
	if (pvar >= 0 && ptp->fields[pvar].type != NULL) {
	    lv = ParseLabels(interp, ptp->fields[pvar].type, val, 1, &perr,
		    flags);
	    if (perr) {
		Tcl_BounceRefCount(val);
		return TCL_ERROR;
	    }
	    if (lv != NULL) {
		Tcl_BounceRefCount(val);
		val = lv;
	    }
	    Tcl_IncrRefCount(val);
	    if (TclTypeComplete(interp, ptp, val, pvar, NULL) != TCL_OK) {
		Tcl_DecrRefCount(val);
		return TCL_ERROR;
	    }
	    typed = TclNewAnnotated(interp, ptp, pvar, val);
	    Tcl_DecrRefCount(val);
	    Tcl_IncrRefCount(typed);
	    pushed = typed;
	    if (at < 0) {
		Tcl_SetObjResult(interp, typed);
		Tcl_DecrRefCount(typed);
		return TCL_OK;
	    }
	    hold = typed;
	    goto notes;
	}
	lv = ParseLabels(interp, ptp, val, depth0, &perr, flags);	/* v17z */
	if (perr) {
	    Tcl_BounceRefCount(val);
	    return TCL_ERROR;
	}
	if (lv != NULL) {
	    Tcl_BounceRefCount(val);
	    val = lv;
	}
	Tcl_IncrRefCount(val);
	{
	    Tcl_Obj *tx = Tcl_NewStringObj(text + 1, tl);

	    Tcl_IncrRefCount(tx);
	    pushed = TclAnnotPush(val, tx);
	    Tcl_IncrRefCount(pushed);
	    Tcl_DecrRefCount(tx);
	}
	rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &typed);
	if (rc == TCL_OK) {
	    Tcl_IncrRefCount(typed);
	}
	Tcl_DecrRefCount(pushed);
	Tcl_DecrRefCount(val);
	if (rc != TCL_OK) {
	    return rc;
	}
	pushed = typed;
	if (at < 0) {
	    Tcl_SetObjResult(interp, typed);
	    Tcl_DecrRefCount(typed);
	    return TCL_OK;
	}
	hold = typed;			/* les notes s'empilent dessus */
    } else if (depth0 > 0 && (flags & TCL_CANON_DEEP)) {
	/* v18k : {@n}contenu dans une structure : relu dans le type des
	 * éléments (ses propres éléments préfixés ; {}texte, un scalaire
	 * échappé), le type n'est pas posé */
	int perr = 0;
	Tcl_Obj *lv = ParseElem(interp, ctx, val, depth0, &perr, flags);

	if (perr) {
	    Tcl_BounceRefCount(val);
	    return TCL_ERROR;
	}
	if (lv != NULL) {
	    Tcl_BounceRefCount(val);
	    val = lv;
	}
	pushed = val;
    }
    if (0) {
      untyped:
	pushed = val;
    }
  notes:
    if (at >= 0) {
	/* les notes, décodées, empilées dans l'ordre */
	Tcl_DString nd;
	const char *p = text + at + 1, *end = text + close;

	Tcl_DStringInit(&nd);
	Tcl_IncrRefCount(pushed);	/* (une référence à nous, v17z) */
	noteTexts = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(noteTexts);
	int ndepth = 0, quoted = 0, tree = 0;

	while (p <= end) {
	    if (p < end && *p == '"') {
		quoted = !quoted;
		tree = 1;
	    } else if (p < end && !quoted && *p == '(') {
		ndepth++;
		tree = 1;
	    } else if (p < end && !quoted && *p == ')' && ndepth > 0) {
		ndepth--;
	    }
	    if (p == end || (*p == ',' && ndepth == 0 && !quoted)) {
		Tcl_Obj *nt, *np, *pair[2];

		if (Tcl_DStringLength(&nd) == 0) {
		    Tcl_DStringFree(&nd);
		    Tcl_DecrRefCount(noteTexts);
		    Tcl_DecrRefCount(pushed);
		    if (hold != NULL) {
			Tcl_DecrRefCount(hold);
		    }
		    goto bad;
		}
		nt = Tcl_NewStringObj(Tcl_DStringValue(&nd),
			Tcl_DStringLength(&nd));
		/* v18k : un morceau écrit avec des groupes ou des guillemets
		 * est relu en syntaxe de notes (a.(b,c)) ; une virgule n'y
		 * coupe qu'au niveau 0 */
		pair[0] = Tcl_NewBooleanObj(tree);
		pair[1] = nt;
		Tcl_ListObjAppendElement(NULL, noteTexts,
			Tcl_NewListObj(2, pair));
		tree = 0;
		(void) np;
		Tcl_DStringSetLength(&nd, 0);
	    } else if (*p == '%') {
		int h1 = (p + 2 < end) ? HexVal(p[1]) : -1;
		int h2 = (h1 >= 0) ? HexVal(p[2]) : -1;
		char ch;

		if (h2 < 0) {
		    Tcl_DStringFree(&nd);
		    Tcl_DecrRefCount(noteTexts);
		    Tcl_DecrRefCount(pushed);
		    if (hold != NULL) {
			Tcl_DecrRefCount(hold);
		    }
		    goto bad;
		}
		ch = (char) (h1 * 16 + h2);
		Tcl_DStringAppend(&nd, &ch, 1);
		p += 2;
	    } else {
		Tcl_DStringAppend(&nd, p, 1);
	    }
	    p++;
	}
	Tcl_DStringFree(&nd);
	/* v18k : les notes du texte sont des données (src=capteur n'est pas
	 * un type à résoudre) : posées comme note add, jamais en attente */
	res = TclAnnotAddNotes(interp, pushed, noteTexts);
	Tcl_DecrRefCount(noteTexts);
	Tcl_SetObjResult(interp, res);
	Tcl_DecrRefCount(pushed);
	if (hold != NULL) {
	    Tcl_DecrRefCount(hold);
	}
	return TCL_OK;
    } else {
	Tcl_IncrRefCount(pushed);
    }
    rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &res);
    if (rc == TCL_OK) {
	/* v18h : les notes lues dans le texte sont des données : expirées,
	 * jamais une annotation fraîche pour le constructeur suivant */
	if (res != pushed && res->refCount == 0) {
	    TclAnnotExpire(interp, res);
	}
	Tcl_SetObjResult(interp, res);
    }
    Tcl_DecrRefCount(pushed);
    if (hold != NULL) {
	Tcl_DecrRefCount(hold);
    }
    return rc;

  bad:
    ERR(interp, "PARSE", "type parse: \"%s\" is not {TYPE}content, "
	    "{TYPE@notes}content or {@notes}content", text);
    return TCL_ERROR;
}

void
TclTypedSigRetain(void *sigv)
{
    if (sigv != NULL) {
	((TclTypedSig *) sigv)->refCount++;
    }
}

static void
DecrIf(Tcl_Obj *o)
{
    if (o != NULL) {
	Tcl_DecrRefCount(o);
    }
}

void
TclTypedSigRelease(void *sigv)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size i;

    if (sig == NULL || --sig->refCount > 0) {
	return;
    }
    for (i = 0; i < sig->n; i++) {
	TypedArg *a = &sig->a[i];

	DecrIf(a->name);
	DecrIf(a->local);
	DecrIf(a->typeText);
	DecrIf(a->defval);
	DecrIf(a->defcmd);
	DecrIf(a->varElem);
	DecrIf(a->cache[0]);
	DecrIf(a->cache[1]);
	DecrIf(a->lname);
    }
    for (i = 0; i < sig->nopts; i++) {
	DecrIf(sig->opts[i].opt);
    }
    if (sig->opts != NULL) {
	Tcl_Free(sig->opts);
    }
    if (sig->locals != NULL) {
	Tcl_Free(sig->locals);
    }
    if (sig->pos != NULL) {
	Tcl_Free(sig->pos);
    }
    if (sig->a != NULL) {
	Tcl_Free(sig->a);
    }
    DecrIf(sig->optList);
    DecrIf(sig->argsText);
    DecrIf(sig->retText);
    DecrIf(sig->usage);
    SLFreeAny(sig->slp);
    Tcl_Free(sig);
}

/* Le type de retour : un type, ou une somme (les étiquettes {/v}). */
static int
RetTypeCheck(Tcl_Interp *interp, Tcl_Obj *text)
{
    Tcl_Size l;
    const char *t = Tcl_GetStringFromObj(text, &l);
    TclType *tp = TclTypeParse(interp, t, l);

    if (tp == NULL) {
	const char *dot = strrchr(t, '/');
	TclType *sum = (dot != NULL && dot > t)
		? TclTypeParse(interp, t, dot - t) : NULL;

	if (sum != NULL && sum->kind == TCLT_SUM
		&& TclTypeFieldIndex(sum, dot + 1) >= 0) {
	    Tcl_ResetResult(interp);
	    return TCL_OK;		/* {S/v}f : toujours la variante v */
	}
	(void) TclTypeParse(interp, t, l);	/* le message */
	return TCL_ERROR;
    }
    return TCL_OK;
}

/* Une liste invalide qui a un {T}nom (une accolade fermante collée à un
 * nom) : une signature typée ; sinon l'erreur classique de la liste. */
static int
LooksTyped(const char *t, Tcl_Size len)
{
    Tcl_Size i;

    for (i = 0; i + 1 < len; i++) {
	if (t[i] == '}' && !TclIsSpaceProc(t[i + 1]) && t[i + 1] != '}'
		&& t[i + 1] != '{' && t[i + 1] != ';') {
	    return 1;
	}
    }
    return 0;
}

/* v16q : le type de kind sous un nominal, ou NULL. */
static const TclType *
UnderKind(const TclType *tp, TclTypeKind kind)
{
    while (tp != NULL && tp->kind != kind && tp->under != NULL) {
	tp = tp->under;
    }
    return (tp != NULL && tp->kind == kind) ? tp : NULL;
}

static int
IsFlagType(const TclType *tp)
{
    return tp != NULL && tp->reserved && strcmp(tp->name, "flag") == 0;
}

/* Le nom d'une variante : son nom, ou le texte d'une variante littérale. */
static Tcl_Obj *
VariantName(const TclTypeField *f)
{
    return f->name != NULL ? f->name : f->literal;
}

/* Le nom sans son « - » éventuel. */
static Tcl_Obj *
OptLocalName(Tcl_Obj *name)
{
    Tcl_Size l;
    const char *t = Tcl_GetStringFromObj(name, &l);

    if (l > 1 && t[0] == '-') {
	return Tcl_NewStringObj(t + 1, l - 1);
    }
    if (l > 3 && memcmp(t + l - 3, "...", 3) == 0) {
	return Tcl_NewStringObj(t, l - 3);	/* v16y : args... */
    }
    return name;
}

static int
AddOpt(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size *capPtr,
	Tcl_Obj *name, Tcl_Size arg, Tcl_Size variant, Tcl_Size gfield,
	Tcl_Size dep, int nvals, int byName, int isFlag)
{
    Tcl_Size l, i;
    const char *t = Tcl_GetStringFromObj(name, &l);
    OptEntry *e;
    Tcl_Obj *opt;

    opt = (l > 0 && t[0] == '-') ? name
	    : Tcl_ObjPrintf("-%s", t);	/* les variantes : sans « - » */
    Tcl_IncrRefCount(opt);
    for (i = 0; i < sig->nopts; i++) {
	if (strcmp(Tcl_GetString(sig->opts[i].opt), Tcl_GetString(opt)) == 0) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("option \"%s\" is defined "
		    "twice", Tcl_GetString(opt)));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "PROCARGS", (char *) NULL);
	    Tcl_DecrRefCount(opt);
	    return TCL_ERROR;
	}
    }
    if (sig->nopts == *capPtr) {
	*capPtr = (*capPtr == 0) ? 8 : 2 * *capPtr;
	sig->opts = (OptEntry *) Tcl_Realloc(sig->opts,
		sizeof(OptEntry) * *capPtr);
    }
    e = &sig->opts[sig->nopts++];
    e->opt = opt;
    e->arg = arg;
    e->variant = variant;
    e->gfield = gfield;
    e->dep = dep;
    e->nvals = nvals;
    e->byName = byName;
    e->isFlag = isFlag;
    return TCL_OK;
}

/* Les options d'une somme (options exclusives) : une par variante ; une
 * variante produit prend ses champs sans « - » à la suite, ses champs
 * « -x » sont des options dépendantes. gfield >= 0 : dans un groupe. */
static int
AddSumOpts(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size *capPtr,
	const TclType *sum, Tcl_Size arg, Tcl_Size gfield)
{
    Tcl_Size v, d;

    for (v = 0; v < sum->nfields; v++) {
	const TclTypeField *f = &sum->fields[v];
	const TclType *vp;
	Tcl_Obj *vn = VariantName(f);

	if (vn == NULL) {
	    continue;
	}
	if (f->type == NULL || IsFlagType(f->type)) {
	    if (AddOpt(interp, sig, capPtr, vn, arg, v, gfield, -1, 0, 0, 1)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	} else if (gfield < 0 && (vp = UnderKind(f->type, TCLT_PRODUCT))
		!= NULL) {
	    int nv = 0;

	    for (d = 0; d < vp->nfields; d++) {
		if (vp->fields[d].name != NULL
			&& Tcl_GetString(vp->fields[d].name)[0] != '-') {
		    nv++;
		}
	    }
	    if (AddOpt(interp, sig, capPtr, vn, arg, v, -1, -1, nv, 0, 0)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    for (d = 0; d < vp->nfields; d++) {
		const TclTypeField *df = &vp->fields[d];

		if (df->name != NULL && Tcl_GetString(df->name)[0] == '-') {
		    int fl = IsFlagType(df->type);

		    if (AddOpt(interp, sig, capPtr, df->name, arg, v, -1, d,
			    fl ? 0 : 1, 0, fl) != TCL_OK) {
			return TCL_ERROR;
		    }
		}
	    }
	} else if (AddOpt(interp, sig, capPtr, vn, arg, v, gfield, -1, 1, 0, 0)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
    }
    return TCL_OK;
}

static Tcl_Size
SumVariantByName(const TclType *sum, const char *name)
{
    Tcl_Size v;

    for (v = 0; v < sum->nfields; v++) {
	Tcl_Obj *vn = VariantName(&sum->fields[v]);

	if (vn != NULL && strcmp(Tcl_GetString(vn), name) == 0) {
	    return v;
	}
    }
    return -1;
}

static void
AppendSumUsage(Tcl_Obj *u, const TclType *sum)
{
    Tcl_Size v, d;

    Tcl_AppendToObj(u, "?", 1);
    for (v = 0; v < sum->nfields; v++) {
	const TclTypeField *f = &sum->fields[v];
	const TclType *vp;
	Tcl_Obj *vn = VariantName(f);

	if (vn == NULL) {
	    continue;
	}
	Tcl_AppendStringsToObj(u, v > 0 ? "|-" : "-", Tcl_GetString(vn),
		(char *) NULL);
	if (f->type == NULL || IsFlagType(f->type)) {
	    continue;
	}
	if ((vp = UnderKind(f->type, TCLT_PRODUCT)) != NULL) {
	    for (d = 0; d < vp->nfields; d++) {
		const char *dn = vp->fields[d].name
			? Tcl_GetString(vp->fields[d].name) : "?";

		if (dn[0] != '-') {
		    Tcl_AppendStringsToObj(u, " ", dn, (char *) NULL);
		}
	    }
	    for (d = 0; d < vp->nfields; d++) {
		const char *dn = vp->fields[d].name
			? Tcl_GetString(vp->fields[d].name) : "?";

		if (dn[0] == '-') {
		    Tcl_AppendStringsToObj(u, " ?", dn,
			    IsFlagType(vp->fields[d].type) ? "?" : " value?",
			    (char *) NULL);
		}
	    }
	} else {
	    Tcl_AppendToObj(u, " value", -1);
	}
    }
    Tcl_AppendToObj(u, "?", 1);
}

static int
CompareObjStr(const void *a, const void *b)
{
    return strcmp(Tcl_GetString(*(Tcl_Obj *const *) a),
	    Tcl_GetString(*(Tcl_Obj *const *) b));
}

/*
 * v16r : {*}T, {**}T en tête d'une annotation de livraison (type de retour
 * d'une procédure, type {…}mot) : la valeur est vérifiée comme un T, puis
 * rendue DÉPLIÉE, en données Tcl ordinaires : {*} une liste (les valeurs,
 * comme $P(*)), {**} un dict (les noms et les valeurs), en profondeur. Rend
 * 0, 1 ou 2 ; *textPtr perd le préfixe (nouvel objet, référence gardée).
 */
static int
UnfoldPrefix(Tcl_Obj **textPtr)
{
    Tcl_Size l;
    const char *t = Tcl_GetStringFromObj(*textPtr, &l);
    int mode = 0, skip = 0;

    if (l >= 4 && strncmp(t, "{**}", 4) == 0) {
	mode = 2;
	skip = 4;
    } else if (l >= 3 && strncmp(t, "{*}", 3) == 0) {
	mode = 1;
	skip = 3;
    }
    if (mode != 0) {
	Tcl_Obj *rest = Tcl_NewStringObj(t + skip, l - skip);

	Tcl_IncrRefCount(rest);
	Tcl_DecrRefCount(*textPtr);
	*textPtr = rest;
    }
    return mode;
}

/* {**} : la valeur en dicts (produits : nom -> valeur ; somme : nom de la
 * variante -> valeur ; listes et dicts : leurs éléments), en profondeur.
 * Objet neuf ou partagé, sans référence propre. */
static Tcl_Obj *
DictUnfold(Tcl_Obj *obj, const TclType *tp)
{
    Tcl_Obj *content = NULL, **elv, *res;
    TclType *own = NULL;
    int variant = -1;
    Tcl_Size n, i;

    if (TclAnnotInfo(obj, &content, &own, &variant, NULL) == 1
	    && content != NULL && own != NULL) {
	tp = own;
	obj = content;
    } else {
	variant = -1;
	obj = TCL_ANNOT_CONTENT(obj);
    }
    while (tp != NULL && tp->under != NULL && tp->kind != TCLT_PRODUCT
	    && tp->kind != TCLT_LIST && tp->kind != TCLT_DICT
	    && tp->kind != TCLT_SUM) {
	tp = tp->under;
    }
    if (tp == NULL || (tp->kind != TCLT_PRODUCT && tp->kind != TCLT_LIST
	    && tp->kind != TCLT_DICT && tp->kind != TCLT_SUM)) {
	return DeepContent(obj);
    }
    if (TclIsCompact(obj)) {
	/* en cases : la liste des éléments gardée à côté des cases */
	Tcl_Obj *c = TclCompactCache(obj);

	if (c == NULL) {
	    return DeepContent(obj);
	}
	obj = c;
    }
    switch (tp->kind) {
    case TCLT_PRODUCT:
	res = Tcl_NewDictObj();
	if (Tcl_ListObjGetElements(NULL, obj, &n, &elv) == TCL_OK) {
	    for (i = 0; i < n && i < tp->nfields; i++) {
		const TclTypeField *f = &tp->fields[i];

		Tcl_DictObjPut(NULL, res, f->name != NULL ? f->name
			: Tcl_NewWideIntObj(i), DictUnfold(elv[i], f->type));
	    }
	}
	break;
    case TCLT_LIST:
	res = Tcl_NewListObj(0, NULL);
	if (Tcl_ListObjGetElements(NULL, obj, &n, &elv) == TCL_OK) {
	    for (i = 0; i < n; i++) {
		Tcl_ListObjAppendElement(NULL, res, DictUnfold(elv[i],
			tp->elem));
	    }
	}
	break;
    case TCLT_DICT: {
	Tcl_DictSearch search;
	Tcl_Obj *k, *v;
	int done;

	res = Tcl_NewDictObj();
	if (Tcl_DictObjFirst(NULL, obj, &search, &k, &v, &done) == TCL_OK) {
	    for (; !done; Tcl_DictObjNext(&search, &k, &v, &done)) {
		Tcl_DictObjPut(NULL, res, DeepContent(k),
			DictUnfold(v, tp->elem));
	    }
	    Tcl_DictObjDone(&search);
	}
	break;
    }
    default: {				/* TCLT_SUM */
	const TclTypeField *f;

	if (TclSumTagged(tp)) {		/* v16w : "v charge" */
	    Tcl_Obj *pl = NULL;

	    variant = TclSumDecode(tp, obj, &pl);
	    if (pl != NULL) {
		obj = pl;
	    }
	}
	if (variant < 0) {
	    variant = TclTypeSumCurrent(tp, obj);
	}
	if (variant < 0 || variant >= tp->nfields) {
	    res = DeepContent(obj);
	    break;
	}
	f = &tp->fields[variant];
	if (f->type == NULL) {
	    res = obj;			/* une variante littérale : elle-même */
	} else if (f->name != NULL) {
	    res = Tcl_NewDictObj();
	    Tcl_DictObjPut(NULL, res, f->name, DictUnfold(obj, f->type));
	} else {
	    res = DictUnfold(obj, f->type);
	}
	break;
    }
    }
    return res;
}

static Tcl_Obj *
Unfold(Tcl_Obj *value, int mode)
{
    return (mode == 2) ? DictUnfold(value, NULL) : DeepContent(value);
}

/* type {{*}T}mot, type {{**}T}mot : le cast explicite, puis le dépliage,
 * rangé dans le résultat de l'interpréteur. TCL_CONTINUE : pas de préfixe
 * (le cas ordinaire). */
static int
CastWordUnfold(Tcl_Interp *interp, Tcl_Obj *word)
{
    Tcl_Obj *top = NULL, *popped, *text, *pushed, *res = NULL;
    int mode, rc;

    if (!TclIsAnnotated(word)) {
	return TCL_CONTINUE;
    }
    popped = TclAnnotPopTop(word, &top);
    if (popped == NULL || top == NULL) {
	if (popped != NULL) {
	    TclDiscard(popped);
	}
	return TCL_CONTINUE;
    }
    text = Tcl_DuplicateObj(top);
    Tcl_IncrRefCount(text);
    mode = UnfoldPrefix(&text);
    if (mode == 0) {
	Tcl_DecrRefCount(text);
	TclDiscard(popped);
	return TCL_CONTINUE;
    }
    Tcl_IncrRefCount(popped);
    pushed = TclAnnotPush(popped, text);
    Tcl_IncrRefCount(pushed);
    rc = TclAnnotCastWord(interp, pushed, &res);
    if (rc == TCL_OK) {
	Tcl_IncrRefCount(res);
	Tcl_SetObjResult(interp, Unfold(res, mode));
	Tcl_DecrRefCount(res);
    } else if (rc == TCL_CONTINUE) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("type {%s}: nothing to cast",
		Tcl_GetString(top)));
	rc = TCL_ERROR;
    }
    Tcl_DecrRefCount(pushed);
    Tcl_DecrRefCount(popped);
    Tcl_DecrRefCount(text);
    return rc;
}

/*
 * À la définition (proc NOM ARGS CORPS) : *sigPtr reçoit la signature, ou
 * NULL pour une procédure classique (ni liste typée, ni type de retour).
 * *typedArgsPtr : la liste d'arguments est un produit (la procédure est
 * alors créée avec la liste « args », la signature lie les champs).
 */
static int TypedProcSig(Tcl_Interp *interp, Tcl_Obj *nameObj,
	Tcl_Obj *argsObj, void **sigPtr, int *typedArgsPtr);

/*
 * v16u : les types d'une signature se lisent dans l'espace de noms de la
 * procédure (proc {point}::geom::mk {...} : ::geom::point), comme son corps.
 */
int
TclTypedProcSig(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj *argsObj,
	void **sigPtr, int *typedArgsPtr)
{
    return TclTypedProcSigNs(interp, NULL, nameObj, argsObj, sigPtr,
	    typedArgsPtr);
}

/* v17k : l'espace des types donné par l'appelant (une méthode TclOO : celui
 * de sa classe), ou, si NULL, celui du nom (proc, apply). */
int
TclTypedProcSigNs(Tcl_Interp *interp, Tcl_Namespace *typeNsPtr,
	Tcl_Obj *nameObj, Tcl_Obj *argsObj, void **sigPtr, int *typedArgsPtr)
{
    TypeData *d = GetData(interp);
    Namespace *nsPtr = (Namespace *) typeNsPtr, *altNsPtr, *cxtNsPtr, *save;
    const char *simple;
    int rc;

    if (d == NULL) {
	return TypedProcSig(interp, nameObj, argsObj, sigPtr, typedArgsPtr);
    }
    if (nsPtr == NULL) {
	TclGetNamespaceForQualName(interp, TclGetString(nameObj), NULL, 0,
		&nsPtr, &altNsPtr, &cxtNsPtr, &simple);
    }
    save = d->ctxNs;
    if (nsPtr != NULL) {
	d->ctxNs = nsPtr;
    }
    rc = TypedProcSig(interp, nameObj, argsObj, sigPtr, typedArgsPtr);
    d->ctxNs = save;
    return rc;
}

/* Le type de retour porté par l'annotation d'un nom (proc {T}nom) ou d'une
 * lambda (apply {T}{args corps}) : *retPtr (compté) ou NULL. */
static int
RetFromName(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj **retPtr,
	int *unfoldPtr)
{
    Tcl_Obj *ret, *top = NULL, *popped;
    TclType *tp = NULL;

    *retPtr = NULL;
    *unfoldPtr = 0;
    if (!TclIsAnnotated(nameObj)) {
	return TCL_OK;
    }
    popped = TclAnnotPopTop(nameObj, &top);
    if (popped != NULL) {
	ret = Tcl_DuplicateObj(top);
	TclDiscard(popped);
    } else if (TclAnnotInfo(nameObj, NULL, &tp, NULL, NULL) == 1
	    && tp != NULL) {
	ret = Tcl_NewStringObj(tp->name, -1);	/* déjà résolue */
    } else {
	return TCL_OK;
    }
    Tcl_IncrRefCount(ret);
    *unfoldPtr = UnfoldPrefix(&ret);
    if (Tcl_GetCharLength(ret) == 0 || Tcl_GetString(ret)[0] == '@') {
	Tcl_DecrRefCount(ret);		/* proc {}f, une note @ : rien */
	*unfoldPtr = 0;
	return TCL_OK;
    }
    if (RetTypeCheck(interp, ret) != TCL_OK) {
	Tcl_Obj *msg = Tcl_ObjPrintf("bad return type {%s}: ",
		Tcl_GetString(ret));

	Tcl_AppendObjToObj(msg, Tcl_GetObjResult(interp));
	Tcl_SetObjResult(interp, msg);
	Tcl_DecrRefCount(ret);
	return TCL_ERROR;
    }
    *retPtr = ret;
    return TCL_OK;
}

/*
 * v16z : apply {T}{args corps ?ns?} -- une lambda est une procédure sans nom,
 * son type de retour est l'annotation du mot lambda.
 *
 * TclTypedLambdaFor : l'objet lambda à convertir. Le littéral {T}{...} est
 * refait à chaque exécution (::tcl::annotraw copie le contenu) : sans cache,
 * la Proc serait reconstruite à chaque appel. La table d'interpréteur garde
 * une lambda par texte "{T}contenu" ; au-delà de LAMBDAS_MAX entrées, elle
 * est vidée. Une valeur qui porte aussi des notes n'est pas mise en cache.
 * Rend un objet non possédé.
 *
 * TclTypedLambdaRet : pose le type de retour sur la signature d'une Proc
 * neuve (créée au besoin).
 */
#define LAMBDAS_MAX 512

Tcl_Obj *
TclTypedLambdaFor(Tcl_Interp *interp, Tcl_Obj *lambdaObj)
{
    TypeData *d = GetData(interp);
    Tcl_Obj *content = TCL_ANNOT_CONTENT(lambdaObj), *raw;
    Tcl_HashEntry *hPtr;
    Tcl_DString key;
    Tcl_Size len;
    const char *t;
    int isNew;

    raw = TclAnnotRawText(lambdaObj);
    if (d == NULL || raw == NULL) {
	return content;
    }
    Tcl_DStringInit(&key);
    Tcl_DStringAppend(&key, "{", 1);
    t = Tcl_GetStringFromObj(raw, &len);
    Tcl_DStringAppend(&key, t, len);
    Tcl_DStringAppend(&key, "}", 1);
    t = Tcl_GetStringFromObj(content, &len);
    Tcl_DStringAppend(&key, t, len);
    hPtr = Tcl_FindHashEntry(&d->lambdas, Tcl_DStringValue(&key));
    if (hPtr == NULL) {
	if (d->lambdas.numEntries >= LAMBDAS_MAX) {
	    LambdasFlush(d);
	}
	hPtr = Tcl_CreateHashEntry(&d->lambdas, Tcl_DStringValue(&key),
		&isNew);
	Tcl_IncrRefCount(content);
	Tcl_SetHashValue(hPtr, content);
    }
    Tcl_DStringFree(&key);
    return (Tcl_Obj *) Tcl_GetHashValue(hPtr);
}

int
TclTypedLambdaRet(Tcl_Interp *interp, Tcl_Obj *lambdaObj,
	Tcl_Namespace *nsPtr, void **sigPtr)
{
    TclTypedSig *sig = (TclTypedSig *) *sigPtr;
    TypeData *d = GetData(interp);
    Namespace *save = NULL;
    Tcl_Obj *ret = NULL;
    int unfold = 0, rc;

    if (d != NULL) {
	save = d->ctxNs;	/* les types de l'espace de noms de la lambda */
	d->ctxNs = (Namespace *) nsPtr;
    }
    rc = RetFromName(interp, lambdaObj, &ret, &unfold);
    if (d != NULL) {
	d->ctxNs = save;
    }
    if (rc != TCL_OK) {
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "PROCARGS", (char *) NULL);
	return TCL_ERROR;
    }
    if (ret == NULL) {
	return TCL_OK;
    }
    if (sig == NULL) {
	sig = (TclTypedSig *) Tcl_Alloc(sizeof(TclTypedSig));
	memset(sig, 0, sizeof(TclTypedSig));
	sig->refCount = 1;
	sig->n = -1;
	sig->vpos = -1;
	*sigPtr = sig;
    }
    DecrIf(sig->retText);
    sig->retText = ret;
    sig->unfold = unfold;
    sig->retTp = NULL;
    return TCL_OK;
}

static int
TypedProcSig(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj *argsObj,
	void **sigPtr, int *typedArgsPtr)
{
    Tcl_Obj *ret = NULL, *uopt = NULL, *upos = NULL;
    Tcl_Size len, n, i, cap = 0;
    int unfold = 0;
    const char *text = Tcl_GetStringFromObj(argsObj, &len);
    TclType *prod = NULL;
    TclTypedSig *sig;

    *sigPtr = NULL;
    *typedArgsPtr = 0;
    if (RetFromName(interp, nameObj, &ret, &unfold) != TCL_OK) {
	return TCL_ERROR;
    }
    if (Tcl_ListObjLength(NULL, argsObj, &n) == TCL_OK) {
	/* une liste valide reste classique ({a b}, {a {b 2}}) ; avec des
	 * « ; », elle est typée si elle se lit comme un produit */
	if (memchr(text, ';', len) != NULL) {
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    prod = TclTypeParse(interp, text, len);
	    if (prod == NULL || prod->kind != TCLT_PRODUCT) {
		prod = NULL;
	    }
	    Tcl_RestoreInterpState(interp, st);
	}
    } else if (LooksTyped(text, len)) {
	prod = TclTypeParse(interp, text, len);
	if (prod == NULL || prod->kind != TCLT_PRODUCT) {
	    if (prod != NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("a typed argument list "
			"is a product: {{T}a; {T}b ?= v}, not %s", prod->name));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "PROCARGS",
			(char *) NULL);
	    }
	    if (ret != NULL) {
		Tcl_DecrRefCount(ret);
	    }
	    return TCL_ERROR;
	}
    }
    if (prod == NULL && ret == NULL) {
	return TCL_OK;			/* procédure classique */
    }
    sig = (TclTypedSig *) Tcl_Alloc(sizeof(TclTypedSig));
    memset(sig, 0, sizeof(TclTypedSig));
    sig->refCount = 1;
    sig->n = -1;
    sig->vpos = -1;
    sig->retText = ret;
    sig->unfold = (ret != NULL) ? unfold : 0;
    if (prod != NULL) {
	uopt = Tcl_NewObj();
	upos = Tcl_NewObj();
	Tcl_IncrRefCount(uopt);
	Tcl_IncrRefCount(upos);
	sig->n = prod->nfields;
	sig->a = (TypedArg *) Tcl_Alloc(sizeof(TypedArg) * (prod->nfields + 1));
	memset(sig->a, 0, sizeof(TypedArg) * (prod->nfields + 1));
	sig->pos = (Tcl_Size *) Tcl_Alloc(sizeof(Tcl_Size)
		* (prod->nfields + 1));
	for (i = 0; i < prod->nfields; i++) {
	    TclTypeField *f = &prod->fields[i];
	    TypedArg *a = &sig->a[i];
	    const char *nm;
	    const TclType *st;
	    Tcl_Obj *u;

	    if (f->name == NULL || f->type == NULL) {
		Tcl_SetObjResult(interp, Tcl_NewStringObj("every field of a "
			"typed argument list needs a type and a name", -1));
		goto sigError;
	    }
	    nm = Tcl_GetString(f->name);
	    a->name = f->name;
	    Tcl_IncrRefCount(a->name);
	    a->local = OptLocalName(f->name);
	    Tcl_IncrRefCount(a->local);
	    a->typeText = TypeTextObj(f->type, 2);
	    if (f->defval) {
		a->defval = f->defval;
		Tcl_IncrRefCount(a->defval);
	    }
	    if (f->defcmd) {
		a->defcmd = f->defcmd;
		Tcl_IncrRefCount(a->defcmd);
	    }
	    a->tp = f->type;
	    a->lidx = -1;
	    if (f->type->kind == TCLT_VAR) {
		/* {var.T}n, {var.T}-o : un lien vers la variable de l'appelant
		 * (v16y : aussi pour une option) */
		a->isVar = 1;
		if (f->type->elem != NULL
			&& !TclTypeIsPlainString(f->type->elem)) {
		    a->varElem = TypeTextObj(f->type->elem, 2);
		}
	    }
	    if (nm[0] == '-') {
		/* v16q : une option */
		if (Tcl_GetCharLength(uopt) > 0) {
		    Tcl_AppendToObj(uopt, " ", 1);
		}
		if (IsFlagType(f->type)) {
		    a->optKind = OPT_SCALAR;
		    a->isFlag = 1;
		    if (AddOpt(interp, sig, &cap, f->name, i, -1, -1, -1, 0, 0,
			    1) != TCL_OK) {
			goto sigError;
		    }
		    Tcl_AppendStringsToObj(uopt, "?", nm, "?", (char *) NULL);
		} else if ((st = UnderKind(f->type, TCLT_SUM)) != NULL) {
		    a->optKind = OPT_EXCL;
		    a->sub = (TclType *) st;
		    if (AddOpt(interp, sig, &cap, f->name, i, -1, -1, -1, 1, 1,
			    0) != TCL_OK
			    || AddSumOpts(interp, sig, &cap, st, i, -1)
			    != TCL_OK) {
			goto sigError;
		    }
		    if (a->defcmd != NULL || (a->defval != NULL
			    && SumVariantByName(st, Tcl_GetString(a->defval))
			    < 0)) {
			Tcl_SetObjResult(interp, Tcl_ObjPrintf("the default of "
				"option \"%s\" must name one of its variants",
				nm));
			goto sigError;
		    }
		    AppendSumUsage(uopt, st);
		} else if ((st = UnderKind(f->type, TCLT_PRODUCT)) != NULL) {
		    Tcl_Size g;

		    a->optKind = OPT_GROUP;
		    a->sub = (TclType *) st;
		    for (g = 0; g < st->nfields; g++) {
			const TclTypeField *gf = &st->fields[g];
			const TclType *gs;

			if (gf->name == NULL || gf->type == NULL) {
			    continue;
			}
			if (g > 0) {
			    Tcl_AppendToObj(uopt, " ", 1);
			}
			if (IsFlagType(gf->type)) {
			    if (AddOpt(interp, sig, &cap, gf->name, i, -1, g, -1,
				    0, 0, 1) != TCL_OK) {
				goto sigError;
			    }
			    Tcl_AppendStringsToObj(uopt, "?-",
				    Tcl_GetString(gf->name), "?", (char *) NULL);
			} else if ((gs = UnderKind(gf->type, TCLT_SUM)) != NULL) {
			    if (AddOpt(interp, sig, &cap, gf->name, i, -1, g, -1,
				    1, 1, 0) != TCL_OK
				    || AddSumOpts(interp, sig, &cap, gs, i, g)
				    != TCL_OK) {
				goto sigError;
			    }
			    AppendSumUsage(uopt, gs);
			} else {
			    if (AddOpt(interp, sig, &cap, gf->name, i, -1, g, -1,
				    1, 0, 0) != TCL_OK) {
				goto sigError;
			    }
			    Tcl_AppendStringsToObj(uopt, "?-",
				    Tcl_GetString(gf->name), " value?",
				    (char *) NULL);
			}
		    }
		} else {
		    a->optKind = OPT_SCALAR;
		    if (AddOpt(interp, sig, &cap, f->name, i, -1, -1, -1, 1, 0,
			    0) != TCL_OK) {
			goto sigError;
		    }
		    Tcl_AppendStringsToObj(uopt, "?", nm,
			    a->isVar ? " varName?" : " value?", (char *) NULL);
		}
		continue;
	    }
	    if (!a->defval && !a->defcmd) {
		const TclType *pt = UnderKind(f->type, TCLT_PRODUCT);
		Tcl_Size j;

		if (pt != NULL && pt->nfields > 0) {
		    a->allDefault = 1;
		    for (j = 0; j < pt->nfields; j++) {
			if (!pt->fields[j].defval && !pt->fields[j].defcmd) {
			    a->allDefault = 0;
			}
		    }
		}
	    }
	    u = upos;
	    if (Tcl_GetCharLength(u) > 0) {
		Tcl_AppendToObj(u, " ", 1);
	    }
	    if (strlen(nm) > 3 && strcmp(nm + strlen(nm) - 3, "...") == 0) {
		/* v16y : {T}nom... : variadique, n'importe où ; sans défaut,
		 * au moins une fois ; un produit s'étale sur ses champs */
		const TclType *pt = UnderKind(f->type, TCLT_PRODUCT);
		Tcl_Obj *words, *et;
		const char *ett;
		Tcl_Size k;

		if (sig->vpos >= 0) {
		    Tcl_SetObjResult(interp, Tcl_NewStringObj("a typed "
			    "argument list has at most one variadic field", -1));
		    goto sigError;
		}
		if (a->isVar) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf("variadic field "
			    "\"%s\" cannot be a var.T", nm));
		    goto sigError;
		}
		a->group = (pt != NULL && pt->nfields > 0) ? pt->nfields : 1;
		a->vmin = !(a->defval || a->defcmd);
		a->allDefault = 0;
		/* la locale est une liste de T */
		et = a->typeText;
		ett = Tcl_GetString(et);
		a->typeText = (strpbrk(ett, " ;,|") != NULL)
			? Tcl_ObjPrintf("list.{%s}", ett)
			: Tcl_ObjPrintf("list.%s", ett);
		Tcl_IncrRefCount(a->typeText);
		Tcl_DecrRefCount(et);
		words = Tcl_NewObj();
		for (k = 0; k < a->group; k++) {
		    Tcl_AppendStringsToObj(words, k ? " " : "",
			    Tcl_GetString(pt != NULL && pt->nfields > 0
				? pt->fields[k].name : a->local), (char *) NULL);
		}
		Tcl_IncrRefCount(words);
		if (a->vmin) {
		    Tcl_AppendPrintfToObj(u, "%s ?%s ...?", Tcl_GetString(words),
			    Tcl_GetString(words));
		} else {
		    Tcl_AppendPrintfToObj(u, "?%s ...?", Tcl_GetString(words));
		}
		Tcl_DecrRefCount(words);
		sig->vpos = sig->npos;
		sig->pos[sig->npos++] = i;
		continue;
	    }
	    if (sig->vpos >= 0 && (a->defval || a->defcmd || a->allDefault)) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("argument \"%s\" after "
			"a variadic field cannot have a default", nm));
		goto sigError;
	    }
	    if (i == prod->nfields - 1 && strcmp(nm, "args") == 0
		    && sig->vpos < 0
		    && f->type->kind == TCLT_LIST && f->type->arity < 0
		    && !a->defval && !a->defcmd) {
		sig->rest = 1;
		Tcl_AppendToObj(u, "?arg ...?", -1);
		continue;
	    }
	    sig->pos[sig->npos++] = i;
	    if (a->defval || a->defcmd || a->allDefault) {
		Tcl_AppendStringsToObj(u, "?", nm, "?", (char *) NULL);
	    } else {
		Tcl_AppendToObj(u, nm, -1);
	    }
	}
	if (Tcl_GetCharLength(uopt) > 0) {
	    Tcl_AppendToObj(uopt, " ?--?", -1);	/* la fin des options */
	}
	if (Tcl_GetCharLength(uopt) > 0 && Tcl_GetCharLength(upos) > 0) {
	    Tcl_AppendToObj(uopt, " ", 1);
	}
	Tcl_AppendObjToObj(uopt, upos);
	sig->usage = uopt;
	Tcl_DecrRefCount(upos);
	if (sig->nopts > 0) {
	    Tcl_Obj **names = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
		    * sig->nopts);

	    for (i = 0; i < sig->nopts; i++) {
		names[i] = sig->opts[i].opt;
	    }
	    qsort(names, sig->nopts, sizeof(Tcl_Obj *), CompareObjStr);
	    sig->optList = Tcl_NewObj();
	    Tcl_IncrRefCount(sig->optList);
	    for (i = 0; i < sig->nopts; i++) {
		Tcl_AppendStringsToObj(sig->optList, i == 0 ? "" : ", ",
			Tcl_GetString(names[i]), (char *) NULL);
	    }
	    /* -- termine les options : rappelé comme dans regexp */
	    Tcl_AppendToObj(sig->optList, " or --", -1);
	    Tcl_Free(names);
	}
	sig->argsText = TypeTextObj(prod, 1);
	*typedArgsPtr = 1;
    }
    *sigPtr = sig;
    return TCL_OK;

  sigError:
    Tcl_SetErrorCode(interp, "TCL", "TYPE", "PROCARGS", (char *) NULL);
    DecrIf(uopt);
    DecrIf(upos);
    TclTypedSigRelease(sig);
    return TCL_ERROR;
}

static int
TypedArgsWrong(Tcl_Interp *interp, TclTypedSig *sig, CallFrame *framePtr,
	Tcl_Size skip)
{
    Tcl_Obj *msg = Tcl_NewStringObj("wrong # args: should be \"", -1);
    Tcl_Size i;

    for (i = 0; i < skip; i++) {
	Tcl_AppendObjToObj(msg, framePtr->objv[i]);
	Tcl_AppendToObj(msg, " ", 1);
    }
    Tcl_AppendObjToObj(msg, sig->usage);
    Tcl_AppendToObj(msg, "\"", 1);
    Tcl_SetObjResult(interp, msg);
    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
    return TCL_ERROR;
}

static int
TypedArgError(Tcl_Interp *interp, TypedArg *a)
{
    Tcl_Obj *msg = Tcl_ObjPrintf("%s \"%s\": ", a->optKind ? "option"
	    : "argument", Tcl_GetString(a->name));

    Tcl_AppendObjToObj(msg, Tcl_GetObjResult(interp));
    Tcl_SetObjResult(interp, msg);
    if (a->tp != NULL && !a->tp->nominal && a->tp->variantOf == NULL
	    && (a->tp->kind == TCLT_PRODUCT || a->tp->kind == TCLT_SUM)) {
	/* un produit écrit dans la signature : son texte, pas prod<…> (v18b :
	 * pas un type de variante, qui a un nom lisible) */
	Tcl_Obj *txt = Tcl_ObjPrintf("{%s}", Tcl_GetString(a->typeText));

	Tcl_IncrRefCount(txt);
	TclTypeResultRename(interp, a->tp->name, Tcl_GetString(txt));
	Tcl_DecrRefCount(txt);
    }
    return TCL_ERROR;
}

/* Le champ (un champ positionnel ou le reste) attend-il une somme (dont une
 * étiquette {/v} nomme la variante) ? -1 : aucun champ. */
static int
LabelForSum(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size field)
{
    TclType *tp;

    if (field < 0) {
	return 0;
    }
    tp = TclAnnotTypeOf(interp, sig->a[field].typeText);
    if (tp != NULL && field == sig->n - 1 && sig->rest) {
	tp = tp->elem;
    }
    return UnderKind(tp, TCLT_SUM) != NULL;
}

/* Déclare la locale nameObj, de type typeText, valeur v. */
static int
DeclareLocalTyped(Tcl_Interp *interp, Tcl_Obj *nameObj, Tcl_Obj *typeText,
	Tcl_Obj *v)
{
    Tcl_Obj *typed = NULL;

    if (DeclareTyped(interp, typeText, v, 0, &typed) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(typed);
    if (TclTypedVarDeclare(interp, nameObj, typed) == NULL) {
	Tcl_DecrRefCount(typed);
	return TCL_ERROR;
    }
    Tcl_DecrRefCount(typed);
    return TCL_OK;
}

/* v16s : la locale compilée d'un champ (AddTypedLocals, tclProc.c), par
 * son indice, vérifié par son nom ; NULL si le champ n'en a pas. */
static Var *
FieldVar(Tcl_Interp *interp, TypedArg *a)
{
    CallFrame *framePtr = ((Interp *) interp)->varFramePtr;
    Tcl_Size i, n = framePtr->numCompiledLocals, ll;
    const char *ln = Tcl_GetStringFromObj(a->local, &ll);

    if (framePtr->localCachePtr == NULL) {
	return NULL;
    }
    if (a->lidx >= 0 && a->lidx < n
	    && localName(framePtr, a->lidx) == a->lname) {
	return &framePtr->compiledLocals[a->lidx];
    }
    for (i = 0; i < n; i++) {
	Tcl_Obj *nm = localName(framePtr, i);
	Tcl_Size l;

	if (nm != NULL && strcmp(Tcl_GetStringFromObj(nm, &l), ln) == 0
		&& l == ll) {
	    a->lidx = i;
	    Tcl_IncrRefCount(nm);	/* tenu : son adresse reste la sienne */
	    DecrIf(a->lname);
	    a->lname = nm;
	    return &framePtr->compiledLocals[i];
	}
    }
    return NULL;
}

/* v16s : déclare la locale du champ a (type résolu une fois par génération
 * des types, locale compilée trouvée par son indice). */
static int
DeclareField(Tcl_Interp *interp, TypedArg *a, Tcl_Obj *v)
{
    Tcl_Obj *typed = NULL, *res;
    size_t uid, gen = 0;		/* (initialisé : -Wmaybe-uninitialized sous MinGW) */
    Var *varPtr;

    (void) TclTypesGeneration(interp, &uid, &gen);
    if (a->ctp == NULL || a->ctpGen != gen) {
	a->ctp = TclAnnotTypeOf(interp, a->typeText);
	a->ctpGen = gen;
    }
    if (DeclareTypedTp(interp, a->ctp, a->typeText, v, 0, &typed)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(typed);
    varPtr = FieldVar(interp, a);
    res = (varPtr != NULL)
	    ? TclTypedVarDeclareVar(interp, varPtr, NULL, a->local, typed)
	    : TclTypedVarDeclare(interp, a->local, typed);
    Tcl_DecrRefCount(typed);
    return (res != NULL) ? TCL_OK : TCL_ERROR;
}

/* La valeur absente d'une option ou d'un champ : son défaut (ou 0 pour un
 * drapeau), NULL si aucun (la locale reste indéfinie). Référence propre. */
static int
OptDefault(Tcl_Interp *interp, const TclTypeField *f, int isFlag,
	Tcl_Obj **vPtr)
{
    *vPtr = NULL;
    if (f->defval != NULL) {
	*vPtr = f->defval;
    } else if (f->defcmd != NULL) {
	if (Tcl_EvalObjEx(interp, f->defcmd, 0) != TCL_OK) {
	    return TCL_ERROR;
	}
	*vPtr = Tcl_GetObjResult(interp);
    } else if (isFlag) {
	*vPtr = Tcl_NewWideIntObj(0);
    }
    if (*vPtr != NULL) {
	Tcl_IncrRefCount(*vPtr);
    }
    return TCL_OK;
}

/* Cherche un mot d'option : le nom exact, ou un préfixe unique. -1 : aucun
 * (*ambigPtr : plusieurs). */
static Tcl_Size
FindOpt(TclTypedSig *sig, const char *w, Tcl_Size wl, int *ambigPtr)
{
    Tcl_Size i, found = -1, nf = 0;

    *ambigPtr = 0;
    for (i = 0; i < sig->nopts; i++) {
	Tcl_Size ol;
	const char *o = Tcl_GetStringFromObj(sig->opts[i].opt, &ol);

	if (ol == wl && memcmp(o, w, wl) == 0) {
	    return i;
	}
	if (ol > wl && memcmp(o, w, wl) == 0) {
	    found = i;
	    nf++;
	}
    }
    if (nf > 1) {
	*ambigPtr = 1;
	return -1;
    }
    return found;
}

static int
OptErr(Tcl_Interp *interp, const char *code, Tcl_Obj *msg)
{
    Tcl_SetObjResult(interp, msg);
    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", code, (char *) NULL);
    return TCL_ERROR;
}

/*
 * Les options d'un champ : ov[e] est la valeur donnée à l'option e (NULL :
 * absente ; un objet « 1 » pour un drapeau ; le mot, ou la liste des mots
 * pour une variante produit).
 */
/*
 * {var.T}n (argument ou option) : n est liée à la variable de l'appelant
 * nommée par v ; sa valeur courante, si elle existe, doit être un T.
 */
static int
BindVarArg(Tcl_Interp *interp, TypedArg *a, Tcl_Obj *v)
{
    Tcl_Obj *cur, *typed = NULL;

    if (Tcl_UpVar2(interp, "1", Tcl_GetString(TCL_ANNOT_CONTENT(v)),
	    NULL, Tcl_GetString(a->local != NULL ? a->local : a->name), 0)
	    != TCL_OK) {
	return TypedArgError(interp, a);
    }
    if (a->varElem != NULL) {
	cur = Tcl_ObjGetVar2(interp, a->local != NULL ? a->local : a->name,
		NULL, 0);
	if (cur != NULL) {
	    Tcl_IncrRefCount(cur);
	    if (DeclareTyped(interp, a->varElem, cur, 0, &typed) != TCL_OK) {
		Tcl_DecrRefCount(cur);
		return TypedArgError(interp, a);
	    }
	    TclDiscard(typed);
	    Tcl_DecrRefCount(cur);
	}
    }
    return TCL_OK;
}

/*
 * v16y : une option absente dont le défaut est calculé ([cmd], $var) est
 * liée après les arguments positionnels : son défaut peut les lire.
 */
static int
OptDeferred(TclTypedSig *sig, Tcl_Size ai, Tcl_Obj **ov)
{
    TypedArg *a = &sig->a[ai];
    Tcl_Size e;

    if (a->optKind != OPT_SCALAR || a->isFlag || a->defcmd == NULL) {
	return 0;
    }
    for (e = 0; e < sig->nopts; e++) {
	if (sig->opts[e].arg == ai && ov[e] != NULL) {
	    return 0;
	}
    }
    return 1;
}

static int
BindOption(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size ai, Tcl_Obj **ov)
{
    TypedArg *a = &sig->a[ai];
    Tcl_Size e, chosen = -1, ce = -1;

    if (a->optKind == OPT_SCALAR) {
	Tcl_Obj *v = NULL;
	TclTypeField fake;
	int slot = 0;
	size_t uid, gen = 0;		/* (initialisé : -Wmaybe-uninitialized sous MinGW) */

	for (e = 0; e < sig->nopts; e++) {
	    if (sig->opts[e].arg == ai && ov[e] != NULL) {
		v = ov[e];
		Tcl_IncrRefCount(v);
	    }
	}
	if (a->isVar) {
	    /* v16y : {var.T}-o NOM : o est la variable NOM de l'appelant */
	    int rc;

	    if (v == NULL) {
		memset(&fake, 0, sizeof(fake));
		fake.defval = a->defval;
		fake.defcmd = a->defcmd;
		if (OptDefault(interp, &fake, 0, &v) != TCL_OK) {
		    return TypedArgError(interp, a);
		}
		if (v == NULL) {
		    return TCL_OK;	/* absente, sans défaut : indéfinie */
		}
	    }
	    rc = BindVarArg(interp, a, v);
	    Tcl_DecrRefCount(v);
	    return rc;
	}
	if ((v == NULL && a->defcmd == NULL) || a->isFlag) {
	    /* le défaut, ou un drapeau : une valeur typée, faite une fois */
	    if (v != NULL) {
		slot = 1;
		Tcl_DecrRefCount(v);
		v = NULL;
	    }
	    (void) TclTypesGeneration(interp, &uid, &gen);
	    if (a->cacheGen != gen) {
		DecrIf(a->cache[0]);
		DecrIf(a->cache[1]);
		a->cache[0] = a->cache[1] = NULL;
		a->cacheGen = gen;
	    }
	    if (a->cache[slot] == NULL) {
		Tcl_Obj *raw = NULL, *typed = NULL;

		if (slot == 1) {
		    raw = Tcl_NewWideIntObj(1);
		    Tcl_IncrRefCount(raw);
		} else {
		    memset(&fake, 0, sizeof(fake));
		    fake.defval = a->defval;
		    if (OptDefault(interp, &fake, a->isFlag, &raw) != TCL_OK) {
			return TypedArgError(interp, a);
		    }
		    if (raw == NULL) {
			return TCL_OK;	/* absente, sans défaut : indéfinie */
		    }
		}
		if (DeclareTyped(interp, a->typeText, raw, 0, &typed)
			!= TCL_OK) {
		    Tcl_DecrRefCount(raw);
		    return TypedArgError(interp, a);
		}
		Tcl_IncrRefCount(typed);
		Tcl_DecrRefCount(raw);
		a->cache[slot] = typed;
	    }
	    {
		Var *fv = FieldVar(interp, a);

		if ((fv != NULL ? TclTypedVarDeclareVar(interp, fv, NULL,
			a->local, a->cache[slot])
			: TclTypedVarDeclare(interp, a->local, a->cache[slot]))
			== NULL) {
		    return TypedArgError(interp, a);
		}
	    }
	    return TCL_OK;
	}
	if (v == NULL) {
	    memset(&fake, 0, sizeof(fake));
	    fake.defval = a->defval;
	    fake.defcmd = a->defcmd;
	    if (OptDefault(interp, &fake, a->isFlag, &v) != TCL_OK) {
		return TypedArgError(interp, a);
	    }
	    if (v == NULL) {
		return TCL_OK;		/* absente, sans défaut : indéfinie */
	    }
	}
	if (DeclareField(interp, a, v) != TCL_OK) {
	    Tcl_DecrRefCount(v);
	    return TypedArgError(interp, a);
	}
	Tcl_DecrRefCount(v);
	return TCL_OK;
    }

    if (a->optKind == OPT_EXCL) {
	const TclType *sum = a->sub;
	const TclTypeField *vf;
	const TclType *vp;
	Tcl_Obj *vn;

	for (e = 0; e < sig->nopts; e++) {
	    OptEntry *oe = &sig->opts[e];
	    Tcl_Size v;

	    if (oe->arg != ai || oe->dep >= 0 || ov[e] == NULL) {
		continue;
	    }
	    if (oe->byName) {
		/* -mode ascii : le nom d'une variante sans valeur */
		v = SumVariantByName(sum, Tcl_GetString(ov[e]));
		if (v < 0 || (sum->fields[v].type != NULL
			&& !IsFlagType(sum->fields[v].type))) {
		    Tcl_Obj *msg = Tcl_ObjPrintf("bad value \"%s\" for option "
			    "\"%s\": must be ", Tcl_GetString(ov[e]),
			    Tcl_GetString(a->name));
		    Tcl_Size k, m = 0, tot = 0;

		    for (k = 0; k < sum->nfields; k++) {
			if (sum->fields[k].type == NULL
				|| IsFlagType(sum->fields[k].type)) {
			    tot++;
			}
		    }
		    for (k = 0; k < sum->nfields; k++) {
			if (sum->fields[k].type == NULL
				|| IsFlagType(sum->fields[k].type)) {
			    m++;
			    Tcl_AppendStringsToObj(msg, m == 1 ? "" : m == tot
				    ? " or " : ", ",
				    Tcl_GetString(VariantName(&sum->fields[k])),
				    (char *) NULL);
			}
		    }
		    return OptErr(interp, "VALUE", msg);
		}
	    } else {
		v = oe->variant;
	    }
	    if (chosen >= 0 && chosen != v) {
		return OptErr(interp, "EXCLUSIVE", Tcl_ObjPrintf(
			"options -%s and -%s are exclusive",
			Tcl_GetString(VariantName(&sum->fields[chosen])),
			Tcl_GetString(VariantName(&sum->fields[v]))));
	    }
	    chosen = v;
	    ce = oe->byName ? -1 : e;
	}
	for (e = 0; e < sig->nopts; e++) {
	    OptEntry *oe = &sig->opts[e];

	    if (oe->arg == ai && oe->dep >= 0 && ov[e] != NULL
		    && oe->variant != chosen) {
		return OptErr(interp, "DEPENDENT", Tcl_ObjPrintf(
			"option \"%s\" requires -%s", Tcl_GetString(oe->opt),
			Tcl_GetString(VariantName(&sum->fields[oe->variant]))));
	    }
	}
	if (chosen < 0) {
	    if (a->defval == NULL) {
		return TCL_OK;		/* aucune : indéfinie */
	    }
	    chosen = SumVariantByName(sum, Tcl_GetString(a->defval));
	}
	vf = &sum->fields[chosen];
	vn = VariantName(vf);
	if (Tcl_ObjSetVar2(interp, a->local, NULL, vn, TCL_LEAVE_ERR_MSG)
		== NULL) {
	    return TypedArgError(interp, a);
	}
	if (vf->type == NULL || IsFlagType(vf->type)) {
	    return TCL_OK;
	}
	if ((vp = UnderKind(vf->type, TCLT_PRODUCT)) != NULL) {
	    /* -command cmd -depth 2 : les champs de la variante, en locales */
	    Tcl_Obj **words = NULL;
	    Tcl_Size nw = 0, k, d;

	    if (ce >= 0) {
		if (sig->opts[ce].nvals == 1) {
		    words = &ov[ce];
		    nw = 1;
		} else {
		    Tcl_ListObjGetElements(NULL, ov[ce], &nw, &words);
		}
	    }
	    for (d = 0, k = 0; d < vp->nfields; d++) {
		const TclTypeField *df = &vp->fields[d];
		Tcl_Obj *v = NULL, *tt, *ln;
		int fl = IsFlagType(df->type), rc;

		if (df->name == NULL) {
		    continue;
		}
		if (Tcl_GetString(df->name)[0] != '-') {
		    if (k < nw) {
			v = words[k];
			Tcl_IncrRefCount(v);
		    }
		    k++;
		} else {
		    for (e = 0; e < sig->nopts; e++) {
			if (sig->opts[e].arg == ai && sig->opts[e].dep == d
				&& sig->opts[e].variant == chosen
				&& ov[e] != NULL) {
			    v = ov[e];
			    Tcl_IncrRefCount(v);
			}
		    }
		}
		if (v == NULL) {
		    if (OptDefault(interp, df, fl, &v) != TCL_OK) {
			return TypedArgError(interp, a);
		    }
		    if (v == NULL) {
			if (Tcl_GetString(df->name)[0] != '-') {
			    return OptErr(interp, "VALUE", Tcl_ObjPrintf(
				    "option \"-%s\" needs a value for \"%s\"",
				    Tcl_GetString(vn),
				    Tcl_GetString(df->name)));
			}
			continue;
		    }
		}
		tt = TypeTextObj(df->type, 2);
		ln = OptLocalName(df->name);
		Tcl_IncrRefCount(ln);
		rc = DeclareLocalTyped(interp, ln, tt, v);
		Tcl_DecrRefCount(ln);
		Tcl_DecrRefCount(tt);
		Tcl_DecrRefCount(v);
		if (rc != TCL_OK) {
		    return TypedArgError(interp, a);
		}
	    }
	    return TCL_OK;
	}
	if (ce >= 0) {
	    /* -command cmd : la locale command */
	    Tcl_Obj *tt = TypeTextObj(vf->type, 2);
	    int rc = DeclareLocalTyped(interp, vn, tt, ov[ce]);

	    Tcl_DecrRefCount(tt);
	    if (rc != TCL_OK) {
		return TypedArgError(interp, a);
	    }
	}
	return TCL_OK;
    }

    /* OPT_GROUP : la valeur du produit, à partir des options données */
    {
	const TclType *gp = a->sub;
	Tcl_Obj **pairs, *content = NULL, *typed;
	Tcl_Size np = 0, g, k;
	int rc = TCL_ERROR;

	pairs = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * 2
		* (gp->nfields + 1));
	for (g = 0; g < gp->nfields; g++) {
	    const TclTypeField *gf = &gp->fields[g];
	    const TclType *gs = UnderKind(gf->type, TCLT_SUM);
	    Tcl_Obj *v = NULL;
	    Tcl_Size gchosen = -1;

	    if (gf->name == NULL) {
		continue;
	    }
	    for (e = 0; e < sig->nopts; e++) {
		OptEntry *oe = &sig->opts[e];
		Tcl_Size vv = -1;

		if (oe->arg != ai || oe->gfield != g || ov[e] == NULL) {
		    continue;
		}
		if (gs != NULL) {
		    vv = oe->byName ? SumVariantByName(gs,
			    Tcl_GetString(ov[e])) : oe->variant;
		    if (gchosen >= 0 && vv >= 0 && vv != gchosen) {
			OptErr(interp, "EXCLUSIVE", Tcl_ObjPrintf(
				"options -%s and -%s are exclusive",
				Tcl_GetString(VariantName(&gs->fields[gchosen])),
				Tcl_GetString(VariantName(&gs->fields[vv]))));
			if (v != NULL) {
			    Tcl_DecrRefCount(v);
			}
			goto groupDone;
		    }
		    if (vv >= 0) {
			gchosen = vv;
		    }
		}
		if (v != NULL) {
		    Tcl_DecrRefCount(v);
		}
		if (gs != NULL && !oe->byName) {
		    const TclTypeField *vf = &gs->fields[oe->variant];

		    if (vf->type == NULL) {
			v = vf->literal;	/* -ascii : le littéral */
		    } else {
			/* -command cmd : la valeur, sa variante nommée */
			Tcl_Obj *lab = Tcl_ObjPrintf("/%s",
				Tcl_GetString(VariantName(vf)));

			Tcl_IncrRefCount(lab);
			v = TclAnnotPush(ov[e], lab);
			Tcl_DecrRefCount(lab);
		    }
		} else {
		    v = ov[e];
		}
		Tcl_IncrRefCount(v);
	    }
	    if (v == NULL && IsFlagType(gf->type) && gf->defval == NULL
		    && gf->defcmd == NULL) {
		v = Tcl_NewWideIntObj(0);
		Tcl_IncrRefCount(v);
	    }
	    if (v != NULL) {
		pairs[np] = gf->name;
		Tcl_IncrRefCount(pairs[np]);
		pairs[np + 1] = v;
		np += 2;
	    }
	}
	if (TclBuildProductNamed(interp, (TclType *) gp, np, pairs, &content)
		!= TCL_OK) {
	    TypedArgError(interp, a);
	    goto groupDone;
	}
	Tcl_IncrRefCount(content);
	typed = TclNewAnnotated(interp, a->tp, -1, content);
	Tcl_DecrRefCount(content);
	Tcl_IncrRefCount(typed);
	if (TclTypedVarDeclare(interp, a->local, typed) == NULL) {
	    Tcl_DecrRefCount(typed);
	    TypedArgError(interp, a);
	    goto groupDone;
	}
	Tcl_DecrRefCount(typed);
	rc = TCL_OK;

      groupDone:
	for (k = 0; k < np; k++) {
	    Tcl_DecrRefCount(pairs[k]);
	}
	Tcl_Free(pairs);
	return rc;
    }
}

/*
 * À l'appel (InitArgsAndLocals, le cadre de la procédure poussé, ses locales
 * prêtes) : la liste d'arguments a été rangée dans « args » (la seule
 * locale formelle) ; les options, puis les champs, sont liés.
 */
int
TclTypedProcBind(Tcl_Interp *interp, void *sigv, Tcl_Size skip)
{
    Interp *iPtr = (Interp *) interp;
    CallFrame *framePtr = iPtr->varFramePtr;
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size objc = framePtr->objc - skip, i = 0, k = 0, j;
    Tcl_Size nf = sig->npos;
    Tcl_Obj *const *objv = framePtr->objv + skip;
    Tcl_Obj **vals, **ov = NULL, *restList = NULL;
    Tcl_Obj *valsBuf[8], *ovBuf[16];
    int seenLabel = 0, rc = TCL_ERROR;
    Tcl_Size restField = sig->rest ? sig->n - 1 : -1;

    if (sig->n < 0) {
	return TCL_OK;			/* seulement un type de retour */
    }
    /* la locale « args » qui a reçu les mots : défaite */
    if (framePtr->numCompiledLocals > 0) {
	Var *av = framePtr->compiledLocals;

	if (av->value.objPtr != NULL && !TclIsVarLink(av)) {
	    Tcl_DecrRefCount(av->value.objPtr);
	}
	av->value.objPtr = NULL;
	av->flags = 0;
    }
    vals = (nf + 1 <= 8) ? valsBuf
	    : (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (nf + 1));
    memset(vals, 0, sizeof(Tcl_Obj *) * (nf + 1));
    if (sig->rest) {
	restList = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(restList);
    }

    /* v16q : les options, au début */
    if (sig->nopts > 0) {
	ov = (sig->nopts <= 16) ? ovBuf
		: (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * sig->nopts);
	memset(ov, 0, sizeof(Tcl_Obj *) * sig->nopts);
	while (i < objc) {
	    Tcl_Size wl, e;
	    const char *w = Tcl_GetStringFromObj(objv[i], &wl);
	    int ambig;
	    OptEntry *oe;
	    Tcl_Obj *v;

	    if (wl < 2 || w[0] != '-') {
		break;
	    }
	    if (wl == 2 && w[1] == '-') {
		i++;			/* -- : fin des options */
		break;
	    }
	    e = FindOpt(sig, w, wl, &ambig);
	    if (e < 0) {
		double d;

		if (!ambig && Tcl_GetDoubleFromObj(NULL, objv[i], &d)
			== TCL_OK) {
		    break;		/* -5 : un argument */
		}
		OptErr(interp, ambig ? "AMBIGUOUS" : "OPTION", Tcl_ObjPrintf(
			"%s option \"%s\": must be %s", ambig ? "ambiguous"
			: "bad", w, Tcl_GetString(sig->optList)));
		goto done;
	    }
	    oe = &sig->opts[e];
	    if (objc - i - 1 < oe->nvals) {
		OptErr(interp, "VALUE", oe->nvals == 1
			? Tcl_ObjPrintf("option \"%s\" needs a value",
			    Tcl_GetString(oe->opt))
			: Tcl_ObjPrintf("option \"%s\" needs %d values",
			    Tcl_GetString(oe->opt), oe->nvals));
		goto done;
	    }
	    if (oe->nvals == 0) {
		v = Tcl_NewWideIntObj(1);
	    } else if (oe->nvals == 1) {
		v = objv[i + 1];
	    } else {
		v = Tcl_NewListObj(oe->nvals, objv + i + 1);
	    }
	    Tcl_IncrRefCount(v);
	    if (ov[e] != NULL) {
		Tcl_DecrRefCount(ov[e]);	/* la dernière l'emporte */
	    }
	    ov[e] = v;
	    i += 1 + oe->nvals;
	}
    }

    if (sig->vpos >= 0) {
	/*
	 * v16y : un champ variadique {T}nom... . Les champs d'avant se
	 * remplissent de gauche à droite (un défaut ne prend un mot que s'il
	 * en reste assez), ceux d'après depuis la fin (TIP 288) ; le milieu
	 * va au champ variadique, par groupes de « group » mots.
	 */
	Tcl_Size n = objc - i, vp = sig->vpos, na = nf - vp - 1;
	Tcl_Size avail = n - na, reqLeft = 0, used = 0, vw, g;
	TypedArg *va = &sig->a[sig->pos[vp]];
	Tcl_Obj *lst;

	for (j = 0; j < vp; j++) {
	    TypedArg *b = &sig->a[sig->pos[j]];

	    if (!(b->defval || b->defcmd || b->allDefault)) {
		reqLeft++;
	    }
	}
	if (avail < reqLeft + va->vmin * va->group) {
	    TypedArgsWrong(interp, sig, framePtr, skip);
	    goto done;
	}
	for (j = 0; j < vp; j++) {
	    TypedArg *b = &sig->a[sig->pos[j]];

	    if (!(b->defval || b->defcmd || b->allDefault)) {
		reqLeft--;
	    } else if (avail - used - reqLeft - va->vmin * va->group < 1) {
		continue;			/* son défaut */
	    }
	    vals[j] = objv[i + used++];
	    Tcl_IncrRefCount(vals[j]);
	}
	vw = avail - used;
	if (vw % va->group != 0) {
	    TypedArgsWrong(interp, sig, framePtr, skip);
	    goto done;
	}
	for (j = 0; j < na; j++) {
	    vals[vp + 1 + j] = objv[i + avail + j];
	    Tcl_IncrRefCount(vals[vp + 1 + j]);
	}
	if (vw > 0 || va->vmin) {
	    lst = Tcl_NewListObj(0, NULL);
	    for (g = 0; g < vw; g += va->group) {
		Tcl_ListObjAppendElement(NULL, lst, va->group == 1
			? objv[i + used + g]
			: Tcl_NewListObj(va->group, objv + i + used + g));
	    }
	    vals[vp] = lst;
	    Tcl_IncrRefCount(lst);
	}				/* sinon : son défaut */
	i = objc;
    }

    for (; i < objc; i++) {
	Tcl_Obj *arg = objv[i], *lab = NULL, *val = arg;
	Tcl_Size fi = -1;

	if (TclIsAnnotated(arg)) {
	    lab = TclAnnotLabelOf(arg);
	}
	if (lab != NULL) {
	    Tcl_Size ll;
	    const char *lt = Tcl_GetStringFromObj(lab, &ll);

	    for (j = 0; j < nf; j++) {
		Tcl_Size nl;
		const char *nt = Tcl_GetStringFromObj(
			sig->a[sig->pos[j]].name, &nl);

		if (nl == ll - 1 && memcmp(nt, lt + 1, nl) == 0) {
		    fi = j;
		    break;
		}
	    }
	    if (fi >= 0) {
		Tcl_Obj *top = NULL, *popped = TclAnnotPopTop(arg, &top);

		if (popped != NULL && top != NULL
			&& strcmp(Tcl_GetString(top), lt) == 0) {
		    val = popped;
		} else if (popped != NULL) {
		    TclDiscard(popped);
		}
	    }
	    if (fi < 0 && !seenLabel && LabelForSum(interp, sig,
		    (k < nf) ? sig->pos[k] : restField) == 0) {
		/* ni un champ, ni la variante d'une somme */
		Tcl_Obj *msg = Tcl_ObjPrintf("unknown argument label {%s}: "
			"must be ", lt);

		for (j = 0; j < nf; j++) {
		    Tcl_AppendStringsToObj(msg, j == 0 ? "" : j == nf - 1
			    ? " or " : ", ",
			    Tcl_GetString(sig->a[sig->pos[j]].name),
			    ":", (char *) NULL);
		}
		Tcl_SetObjResult(interp, msg);
		Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
		Tcl_DecrRefCount(lab);
		goto done;
	    }
	    Tcl_DecrRefCount(lab);
	}
	if (fi >= 0) {
	    if (vals[fi] != NULL) {
		if (val != arg) {
		    TclDiscard(val);
		}
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"argument \"%s\" given twice",
			Tcl_GetString(sig->a[sig->pos[fi]].name)));
		Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
		goto done;
	    }
	    vals[fi] = val;
	    Tcl_IncrRefCount(val);
	    seenLabel = 1;
	} else if (seenLabel) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "positional argument \"%s\" after labelled arguments",
		    Tcl_GetString(arg)));
	    Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
	    goto done;
	} else if (k < nf) {
	    vals[k++] = arg;
	    Tcl_IncrRefCount(arg);
	} else if (restList != NULL) {
	    Tcl_ListObjAppendElement(NULL, restList, arg);
	} else {
	    TypedArgsWrong(interp, sig, framePtr, skip);
	    goto done;
	}
    }

    /*
     * Les options d'abord : un défaut [cmd] d'un argument peut les lire.
     * v16y : une option absente à défaut calculé vient après les arguments
     * (son défaut peut les lire, -fin ?= [llength $l]).
     */
    for (j = 0; j < sig->n; j++) {
	if (sig->a[j].optKind != OPT_NONE && !OptDeferred(sig, j, ov)
		&& BindOption(interp, sig, j, ov) != TCL_OK) {
	    goto done;
	}
    }
    for (j = 0; j < nf; j++) {
	TypedArg *a = &sig->a[sig->pos[j]];
	Tcl_Obj *v = vals[j];

	if (v == NULL) {
	    if (a->defval != NULL) {
		v = a->defval;
	    } else if (a->defcmd != NULL) {
		if (Tcl_EvalObjEx(interp, a->defcmd, 0) != TCL_OK) {
		    TypedArgError(interp, a);
		    goto done;
		}
		v = Tcl_GetObjResult(interp);
	    } else if (a->allDefault) {
		/* {{T}x ?= 0; {T}y ?= 0}dp absent : la valeur des défauts */
		Tcl_Obj *content = NULL;

		if (TclBuildProductNamed(interp,
			(TclType *) UnderKind(a->tp, TCLT_PRODUCT), 0, NULL,
			&content) != TCL_OK) {
		    TypedArgError(interp, a);
		    goto done;
		}
		Tcl_IncrRefCount(content);
		v = TclNewAnnotated(interp, a->tp, -1, content);
		Tcl_DecrRefCount(content);
	    } else if (!seenLabel) {
		TypedArgsWrong(interp, sig, framePtr, skip);
		goto done;
	    } else {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"missing argument \"%s\"", Tcl_GetString(a->name)));
		Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
		goto done;
	    }
	    vals[j] = v;
	    Tcl_IncrRefCount(v);
	}
	if (a->isVar) {
	    /* {var.T}n : n est la variable de l'appelant */
	    if (BindVarArg(interp, a, v) != TCL_OK) {
		goto done;
	    }
	    continue;
	}
	if (DeclareField(interp, a, v) != TCL_OK) {
	    TypedArgError(interp, a);
	    goto done;
	}
    }
    if (restList != NULL) {
	TypedArg *a = &sig->a[restField];

	if (DeclareField(interp, a, restList) != TCL_OK) {
	    TypedArgError(interp, a);
	    goto done;
	}
    }
    for (j = 0; j < sig->n; j++) {
	if (sig->a[j].optKind != OPT_NONE && OptDeferred(sig, j, ov)
		&& BindOption(interp, sig, j, ov) != TCL_OK) {
	    goto done;
	}
    }
    Tcl_ResetResult(interp);
    rc = TCL_OK;

  done:
    for (j = 0; j < nf; j++) {
	if (vals[j] != NULL) {
	    Tcl_DecrRefCount(vals[j]);
	}
    }
    if (ov != NULL) {
	for (j = 0; j < sig->nopts; j++) {
	    if (ov[j] != NULL) {
		Tcl_DecrRefCount(ov[j]);
	    }
	}
	if (ov != ovBuf) {
	    Tcl_Free(ov);
	}
    }
    if (vals != valsBuf) {
	Tcl_Free(vals);
    }
    if (restList != NULL) {
	Tcl_DecrRefCount(restList);
    }
    return rc;
}

/* Le résultat casté, rendu tel quel, ou déplié ({*}T, {**}T). */
static void
SetRet(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *out)
{
    if (sig->unfold == 0) {
	Tcl_SetObjResult(interp, out);
	return;
    }
    Tcl_IncrRefCount(out);
    Tcl_SetObjResult(interp, Unfold(out, sig->unfold));
    Tcl_DecrRefCount(out);
}

/*
 * v18m : le programme en ligne droite d'un corps-expression pur. Une
 * procédure typée dont le corps est une seule expression, un tuple (ou des
 * tuples imbriqués) dont la forme est celle du type de retour, une liste en
 * cases de longueur fixe faite de flottants, et dont les feuilles sont des
 * calculs en flottants sur $P(i.chemin) (P un paramètre typé en cases,
 * chemin littéral) et sur des paramètres {double} : chaque feuille devient
 * un programme MD (celui de type map). À l'appel (tclProc.c,
 * TclNRInterpProcCore), avant la liaison si les mots sont déjà typés
 * (TclTypedProcStraightArgs), sinon après, les entrées sont lues dans
 * les cases, les feuilles calculées en doubles, et le résultat écrit dans
 * des cases neuves : ni objet entre les deux, ni retour par le texte. Au
 * moindre écart (une entrée qui n'est pas dans ses cases, un rang hors de
 * la liste, un résultat non fini, une trace d'exécution) : rien n'est fait,
 * le corps s'exécute comme avant (il est pur : rien à défaire).
 */

typedef struct SLInput {
    Tcl_Size arg;		/* le champ de la signature */
    int cell;			/* 1 : $P(i.chemin) ; 0 : un {double} */
    Tcl_Size idx;		/* le rang dans la liste */
    size_t off;			/* le décalage dans la case */
    int size;			/* 8 ou 4 octets */
    TclCompactLayout *lay;	/* la disposition attendue (du type), ou
				 * NULL : seulement en objets */
    char *path;			/* (pour dédoublonner) */
    int npix;			/* v18m : le même chemin en rangs (champs par
				 * leur position), pour une valeur en objets */
    Tcl_Size pix[16];
} SLInput;

typedef struct SLLeaf {
    MDProg d;			/* (plus utilisé depuis le partage) */
    int nvars;
    int *map;
    int root;			/* v18m : le nœud qui donne la feuille */
} SLLeaf;

/*
 * v18m : les feuilles partagent leurs calculs. Toutes les feuilles sont
 * compilées dans un seul graphe de nœuds (numérotation des valeurs) : un
 * nœud identique (même opération, mêmes opérandes) n'est créé qu'une fois,
 * et calculé une fois à l'exécution, dans l'ordre de création. + et * sont
 * commutatifs au bit près (IEEE 754) : leurs opérandes sont rangés. Le
 * résultat de chaque feuille est celui de l'arbre (mêmes opérations, même
 * ordre) ; les mêmes nœuds refusent (non fini, division par zéro...).
 */
typedef struct SLNode {
    int op;			/* MD_VAR (a : l'entrée), MD_CONST (k),
				 * MD_NEG, MD_ADD... MD_POW, MD_F1, MD_F2 */
    int fn;			/* MD_F1, MD_F2 : la fonction */
    int a, b;			/* les opérandes (nœuds) */
    double k;
} SLNode;

typedef struct SLProg {
    Tcl_Obj *body;		/* le corps compilé (tenu) */
    size_t gen;			/* la génération des types */
    int ok;
    const char *why;		/* sinon, pourquoi */
    Tcl_Obj *whyLeaf;		/* la feuille refusée, ou NULL */
    TclType *retTp;
    Tcl_Size nelem;		/* éléments du résultat */
    int nin, capIn;
    SLInput *in;
    int nleaf, capLeaf;
    SLLeaf *leaf;
    int nal;			/* v18m : les noms d'une affectation par
				 * tuples ((a,b,c),…) = $m : un nom, un champ
				 * de la signature et son chemin (i.j) */
    char *alName[64], *alPath[64];
    Tcl_Size alArg[64];
    int cells;			/* v18m : 1 le résultat écrit en cases ; 0 en
				 * listes, puis le retour typé ordinaire */
    int nshape, capShape;	/* la forme du tuple rendu : -n un tuple de n
				 * morceaux, k >= 0 la feuille k */
    int *shape;
    int nnode, capNode;		/* v18m : le graphe partagé des feuilles */
    SLNode *node;
    int nops;			/* ... ses opérations (ni entrée ni
				 * constante), pour le rapport */
    int nlet;			/* v18m : les affectations de confort
				 * (x = E ; (p,q) = (E1, E2)) : un nom pour
				 * une valeur (un nœud, ou les nœuds d'une
				 * structure), sans variable à l'exécution */
    char *letName[64];
    struct SLVal *letVal[64];
    TclType *alT[64];		/* le type au chemin de chaque nom de motif
				 * (un double, ou une sous-structure) */
    int ndep, capDep;		/* v18m : les procédures développées (et
				 * celles qu'elles développent), à revérifier
				 * à chaque appel */
    struct SLDep *dep;
    Tcl_Namespace *cns;		/* (compilation : l'espace de noms de la
				 * procédure, la profondeur de développement) */
    int cdepth;
    Tcl_HashTable nodeHash;	/* (compilation : un nœud, par son opération
				 * et ses opérandes) */
    int nodeHashInit;
} SLProg;

/* une valeur à la compilation : un flottant (n == 1, t NULL ou double) ou
 * une structure de forme fixe (t), par les nœuds de ses feuilles, dans
 * l'ordre (listes par rang, produits par champ) */
typedef struct SLVal {
    TclType *t;
    int typed;			/* 1 : la valeur porte le type t (un
				 * paramètre, $P(chemin), le résultat d'un
				 * appel, un nom affecté d'une telle valeur) ;
				 * 0 : une liste nue (une partie d'un motif) */
    int n;
    int *nodes;
} SLVal;

typedef struct SLDep {
    Tcl_Obj *name;		/* le nom écrit */
    Namespace *ns;		/* l'espace de noms où il se résout (tenu) */
    Command *cmd;		/* la commande trouvée (tenue), ou NULL */
    Tcl_Size epoch;
} SLDep;

static void
SLValFree(SLVal *v)
{
    if (v != NULL) {
	if (v->nodes != NULL) {
	    Tcl_Free(v->nodes);
	}
	Tcl_Free(v);
    }
}

static void
SLFree(SLProg *p)
{
    int k;

    if (p == NULL) {
	return;
    }
    DecrIf(p->body);
    DecrIf(p->whyLeaf);
    for (k = 0; k < p->nal; k++) {
	Tcl_Free(p->alName[k]);
	Tcl_Free(p->alPath[k]);
    }
    if (p->shape != NULL) {
	Tcl_Free(p->shape);
    }
    for (k = 0; k < p->nin; k++) {
	if (p->in[k].path != NULL) {
	    Tcl_Free(p->in[k].path);
	}
    }
    if (p->in != NULL) {
	Tcl_Free(p->in);
    }
    for (k = 0; k < p->nleaf; k++) {
	if (p->leaf[k].d.ops != NULL) {
	    Tcl_Free(p->leaf[k].d.ops);
	}
	if (p->leaf[k].map != NULL) {
	    Tcl_Free(p->leaf[k].map);
	}
    }
    if (p->leaf != NULL) {
	Tcl_Free(p->leaf);
    }
    if (p->node != NULL) {
	Tcl_Free(p->node);
    }
    for (k = 0; k < p->nlet; k++) {
	Tcl_Free(p->letName[k]);
	SLValFree(p->letVal[k]);
    }
    if (p->nodeHashInit) {
	Tcl_DeleteHashTable(&p->nodeHash);
    }
    for (k = 0; k < p->ndep; k++) {
	Tcl_DecrRefCount(p->dep[k].name);
	TclNsDecrRefCount(p->dep[k].ns);
	if (p->dep[k].cmd != NULL) {
	    TclCleanupCommandMacro(p->dep[k].cmd);
	}
    }
    if (p->dep != NULL) {
	Tcl_Free(p->dep);
    }
    Tcl_Free(p);
}


static void
SLTrim(const char **s, const char **e)
{
    while (*s < *e && isspace(UCHAR(**s))) {
	(*s)++;
    }
    while (*e > *s && isspace(UCHAR((*e)[-1]))) {
	(*e)--;
    }
}


static int SLInputOf(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p,
	Tcl_Size arg, const char *path, Tcl_Size plen);
static Tcl_Size SLArgOf(TclTypedSig *sig, const char *name, Tcl_Size len);
static int SLLeafAddNode(SLProg *p, int node);
static int SLCallCore(Tcl_Interp *interp, SLProg *p, Tcl_Obj *nameObj,
	int nargs, SLVal *args, SLVal *out);
struct SLShape;
static int SHWhole(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p,
	struct SLShape *sh, int x, SLVal *v);
static int SLNodeGet(SLProg *p, int op, int fn, int a, int b, double k);
static SLProg *SLGet(Tcl_Interp *interp, TclTypedSig *sig,
	Tcl_Obj *bodyPtr, Tcl_Namespace *ns, size_t gen, int depth);
static int SLFlatSize(const TclType *t, int depth);
static int SLAllPlain(const TclType *t, int depth);
static int SLCount(const TclType *t);
static TclType *SLChild(const TclType *t, int k);
static int SLSameShape(const TclType *a, const TclType *b, int depth);
static TclType *SLTypeAt(TclType *t, const char *path, Tcl_Size len,
	int *offPtr);

static void
SLShapePush(SLProg *p, int v)
{
    if (p->nshape == p->capShape) {
	p->capShape = p->capShape ? 2 * p->capShape : 32;
	p->shape = (int *) Tcl_Realloc(p->shape, p->capShape * sizeof(int));
    }
    p->shape[p->nshape++] = v;
}

/* le tuple rendu en listes de doubles, d'après la forme */
static Tcl_Obj *
SLBuild(const SLProg *p, const double *out, int *pos)
{
    int v = p->shape[(*pos)++], k;
    Tcl_Obj *l;

    if (v >= 0) {
	return Tcl_NewDoubleObj(out[v]);
    }
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < -v; k++) {
	Tcl_ListObjAppendElement(NULL, l, SLBuild(p, out, pos));
    }
    return l;
}

/* v18m : les feuilles de v à la place de type t (même forme), avec la
 * forme du tuple rendu */
static int
SLPushVal(SLProg *p, const TclType *t, const SLVal *v, int *i)
{
    int k, n;

    if (t->kind == TCLT_DOUBLE) {
	if (*i >= v->n) {
	    return 0;
	}
	SLShapePush(p, p->nleaf);
	return SLLeafAddNode(p, v->nodes[(*i)++]);
    }
    n = SLCount(t);
    SLShapePush(p, -n);
    for (k = 0; k < n; k++) {
	if (!SLPushVal(p, SLChild(t, k), v, i)) {
	    return 0;
	}
    }
    return 1;
}


/* l'entrée (champ arg, chemin path ou NULL) : son rang dans p->in, créée au
 * besoin ; -1 si elle ne se lit pas en ligne droite */
static int
SLInputOf(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, Tcl_Size arg,
	const char *path, Tcl_Size plen)
{
    TclType *tp = TclAnnotTypeOf(interp, sig->a[arg].typeText);
    SLInput in;
    int k;

    if (tp == NULL) {
	Tcl_ResetResult(interp);
	return -1;
    }
    for (k = 0; k < p->nin; k++) {
	if (p->in[k].arg == arg && (path == NULL ? p->in[k].path == NULL
		: (p->in[k].path != NULL
		&& (Tcl_Size) strlen(p->in[k].path) == plen
		&& memcmp(p->in[k].path, path, (size_t) plen) == 0))) {
	    return k;
	}
    }
    memset(&in, 0, sizeof(in));
    in.arg = arg;
    if (path == NULL) {
	if (tp->kind != TCLT_DOUBLE) {
	    return -1;
	}
    } else {
	const char *names[16];
	char buf[128];
	int nn = 0, isFlt;
	Tcl_Size i = 0;
	char *q;

	if (tp->kind == TCLT_PRODUCT && plen > 0
		&& (size_t) plen < sizeof(buf)) {
	    /* v18m : un produit ({cplx}z : z(re)) : en objets, ses champs
	     * par leur position, niveau par niveau */
	    TclType *t = tp;

	    memcpy(buf, path, (size_t) plen);
	    buf[plen] = '\0';
	    names[nn++] = buf;
	    for (q = buf; *q; q++) {
		if (*q == '.') {
		    if (nn == 16) {
			return -1;
		    }
		    *q = '\0';
		    names[nn++] = q + 1;
		}
	    }
	    in.lay = NULL;
	    in.npix = 0;
	    for (k = 0; k < nn; k++) {
		Tcl_Size j = 0;

		if (t->kind == TCLT_PRODUCT) {
		    for (j = 0; j < t->nfields; j++) {
			if (strcmp(Tcl_GetString(t->fields[j].name), names[k])
				== 0) {
			    break;
			}
		    }
		    if (j == t->nfields) {
			return -1;
		    }
		    in.pix[in.npix++] = j;
		    t = t->fields[j].type;
		} else if (t->kind == TCLT_LIST) {
		    const char *z = names[k];

		    if (!isdigit(UCHAR(*z)) || (z[0] == '0' && z[1] != '\0')) {
			return -1;
		    }
		    for (; *z; z++) {
			if (!isdigit(UCHAR(*z)) || j > 100000000) {
			    return -1;
			}
			j = j * 10 + (*z - '0');
		    }
		    if (t->arity > 0 && j >= t->arity) {
			return -1;
		    }
		    in.pix[in.npix++] = j;
		    t = t->elem;
		} else {
		    return -1;
		}
		if (t == NULL) {
		    return -1;
		}
	    }
	    if (t->kind != TCLT_DOUBLE) {
		return -1;
	    }
	    in.cell = 1;
	    in.path = (char *) Tcl_Alloc((size_t) plen + 1);
	    memcpy(in.path, path, (size_t) plen);
	    in.path[plen] = '\0';
	    goto add;
	}
	if (tp->kind != TCLT_LIST || tp->elem == NULL
		|| plen == 0 || (size_t) plen >= sizeof(buf)) {
	    return -1;
	}
	/* v18m : en cases si le type le permet ; sinon (ou si la valeur
	 * n'y est pas) en objets, par le chemin en rangs */
	in.lay = TclCompactLayoutOf(tp->elem);
	memcpy(buf, path, (size_t) plen);
	buf[plen] = '\0';
	names[nn++] = buf;
	for (q = buf; *q; q++) {
	    if (*q == '.') {
		if (nn == 16) {
		    return -1;
		}
		*q = '\0';
		names[nn++] = q + 1;
	    }
	}
	/* le rang : des chiffres, sans zéro de tête */
	q = buf;
	if (!isdigit(UCHAR(*q)) || (q[0] == '0' && q[1] != '\0')) {
	    return -1;
	}
	for (; *q; q++) {
	    if (!isdigit(UCHAR(*q)) || i > 100000000) {
		return -1;
	    }
	    i = i * 10 + (*q - '0');
	}
	for (k = 1; k < nn; k++) {
	    if (*names[k] == '\0') {
		return -1;
	    }
	}
	if (tp->arity > 0 && i >= tp->arity) {
	    return -1;
	}
	if (in.lay != NULL && !(TclCompactLeafOff(tp->elem, nn - 1, names + 1,
		&in.off, &isFlt, &in.size) && isFlt)) {
	    in.lay = NULL;
	}
	{
	    /* le chemin en rangs, et la feuille : un flottant */
	    TclType *t = tp->elem;

	    in.npix = 0;
	    in.pix[in.npix++] = i;
	    for (k = 1; k < nn; k++) {
		if (in.npix == 16) {
		    return -1;
		}
		if (t->kind == TCLT_LIST) {
		    const char *z = names[k];
		    Tcl_Size j = 0;

		    if (!isdigit(UCHAR(*z)) || (z[0] == '0' && z[1] != '\0')) {
			return -1;
		    }
		    for (; *z; z++) {
			if (!isdigit(UCHAR(*z)) || j > 100000000) {
			    return -1;
			}
			j = j * 10 + (*z - '0');
		    }
		    if (t->arity > 0 && j >= t->arity) {
			return -1;
		    }
		    in.pix[in.npix++] = j;
		    t = t->elem;
		} else if (t->kind == TCLT_PRODUCT) {
		    Tcl_Size f;

		    for (f = 0; f < t->nfields; f++) {
			if (strcmp(Tcl_GetString(t->fields[f].name), names[k])
				== 0) {
			    break;
			}
		    }
		    if (f == t->nfields) {
			return -1;
		    }
		    in.pix[in.npix++] = f;
		    t = t->fields[f].type;
		} else {
		    return -1;
		}
		if (t == NULL) {
		    return -1;
		}
	    }
	    if (t->kind != TCLT_DOUBLE) {
		return -1;
	    }
	}
	in.cell = 1;
	in.idx = i;
	in.path = (char *) Tcl_Alloc((size_t) plen + 1);
	memcpy(in.path, path, (size_t) plen);
	in.path[plen] = '\0';
    }
  add:
    if (p->nin == p->capIn) {
	p->capIn = p->capIn ? 2 * p->capIn : 16;
	p->in = (SLInput *) Tcl_Realloc(p->in, p->capIn * sizeof(SLInput));
    }
    p->in[p->nin] = in;
    return p->nin++;
}

/* le champ de la signature dont la locale s'appelle name, ou -1 */
static Tcl_Size
SLArgOf(TclTypedSig *sig, const char *name, Tcl_Size len)
{
    Tcl_Size k, l;

    for (k = 0; k < sig->n; k++) {
	const TypedArg *a = &sig->a[k];
	const char *t;

	if (a->local == NULL || a->isVar || a->optKind != OPT_NONE
		|| a->group != 0) {
	    continue;
	}
	t = Tcl_GetStringFromObj(a->local, &l);
	if (l == len && memcmp(t, name, (size_t) len) == 0) {
	    return k;
	}
    }
    return -1;
}

/* une feuille : $P(chemin) et $d remplacés par $slK, puis le programme */

/* Le nœud (op, fn, a, b, k) : l'existant s'il y en a un, sinon un nouveau. */
static int
SLNodeGet(SLProg *p, int op, int fn, int a, int b, double k)
{
    int i;

    if ((op == MD_ADD || op == MD_MUL) && a > b) {
	int t = a;			/* commutatifs au bit près */

	a = b;
	b = t;
    }
    {
	/* le nœud identique, par une table de hachage (clé : six entiers,
	 * l'opération, la fonction, les opérandes, la constante) */
	int key[6], isNew;
	Tcl_HashEntry *h;

	memset(key, 0, sizeof(key));
	key[0] = op;
	key[1] = fn;
	key[2] = a;
	key[3] = b;
	memcpy(key + 4, &k, sizeof(double));
	if (!p->nodeHashInit) {
	    Tcl_InitHashTable(&p->nodeHash, 6);
	    p->nodeHashInit = 1;
	}
	h = Tcl_CreateHashEntry(&p->nodeHash, (char *) key, &isNew);
	if (!isNew) {
	    return PTR2INT(Tcl_GetHashValue(h));
	}
	Tcl_SetHashValue(h, INT2PTR(p->nnode));
	i = p->nnode;
    }
    (void) i;
    if (p->nnode == p->capNode) {
	p->capNode = p->capNode ? 2 * p->capNode : 64;
	p->node = (SLNode *) Tcl_Realloc(p->node,
		p->capNode * sizeof(SLNode));
    }
    p->node[p->nnode].op = op;
    p->node[p->nnode].fn = fn;
    p->node[p->nnode].a = a;
    p->node[p->nnode].b = b;
    p->node[p->nnode].k = k;
    if (op != MD_VAR && op != MD_CONST) {
	p->nops++;
    }
    return p->nnode++;
}


/* Le graphe sur les entrées in : val[] (nnode doubles). 0 : un nœud refuse,
 * comme MDRun (non fini, division par zéro, racine d'un négatif...). */
static int
SLNodesRun(const SLProg *p, const double *in, double *val)
{
    int i;

    for (i = 0; i < p->nnode; i++) {
	const SLNode *n = &p->node[i];
	double x, y, r;

	switch (n->op) {
	case MD_VAR:
	    val[i] = in[n->a];
	    continue;
	case MD_CONST:
	    val[i] = n->k;
	    continue;
	case MD_NEG:
	    val[i] = -val[n->a];
	    continue;
	case MD_F1:
	    x = val[n->a];
	    switch (n->fn) {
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
	    x = val[n->a];
	    y = val[n->b];
	    switch (n->fn) {
	    case MF_POWF: r = pow(x, y); break;
	    case MF_ATAN2: r = atan2(x, y); break;
	    case MF_FMOD: if (y == 0.0) return 0; r = fmod(x, y); break;
	    default: r = hypot(x, y); break;
	    }
	    break;
	default:
	    x = val[n->a];
	    y = val[n->b];
	    switch (n->op) {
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
	val[i] = r;
    }
    return 1;
}



/* v18m : une feuille donnée par son nœud (une structure placée entière) */
static int
SLLeafAddNode(SLProg *p, int node)
{
    SLLeaf *lf;

    if (p->nleaf == p->capLeaf) {
	p->capLeaf = p->capLeaf ? 2 * p->capLeaf : 16;
	p->leaf = (SLLeaf *) Tcl_Realloc(p->leaf,
		p->capLeaf * sizeof(SLLeaf));
    }
    lf = &p->leaf[p->nleaf++];
    memset(lf, 0, sizeof(*lf));
    lf->root = node;
    return 1;
}

/*
 * v18m : les valeurs à la compilation (SLVal) et le développement des
 * procédures typées appelées dans le corps, [f ARG ...] : la procédure f,
 * elle-même en ligne droite, est recopiée dans le graphe de l'appelant (ses
 * entrées remplacées par les nœuds des arguments), sans appel à
 * l'exécution. Le sens du corps est gardé : f résolue comme le corps la
 * résoudrait (l'espace de noms de la procédure), chaque argument accepté
 * par la liaison de f (le type même du champ pour une valeur typée, la même
 * forme de doubles simples pour une liste nue), un résultat sans arrondi.
 * f, et ce qu'elle développe, revérifiées à chaque appel (SLDepsOk).
 */

/* les feuilles de la structure t au chemin path du champ arg, en entrées */
static int
SLMaterialize(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, Tcl_Size arg,
	Tcl_DString *path, const TclType *t, SLVal *v, int depth)
{
    Tcl_Size old = Tcl_DStringLength(path);
    int k, n;

    if (depth > 8) {
	return 0;
    }
    if (t->kind == TCLT_DOUBLE) {
	int in = SLInputOf(interp, sig, p, arg, Tcl_DStringValue(path), old);

	if (in < 0) {
	    return 0;
	}
	v->nodes[v->n++] = SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
	return 1;
    }
    n = SLCount(t);
    for (k = 0; k < n; k++) {
	char buf[32];

	if (old > 0) {
	    Tcl_DStringAppend(path, ".", 1);
	}
	if (t->kind == TCLT_LIST) {
	    snprintf(buf, sizeof(buf), "%d", k);
	    Tcl_DStringAppend(path, buf, -1);
	} else {
	    Tcl_DStringAppend(path, Tcl_GetString(t->fields[k].name), -1);
	}
	if (!SLMaterialize(interp, sig, p, arg, path, SLChild(t, k), v,
		depth + 1)) {
	    Tcl_DStringSetLength(path, old);
	    return 0;
	}
	Tcl_DStringSetLength(path, old);
    }
    return 1;
}

static void
SLValSet(SLVal *v, TclType *t, int typed, int n)
{
    v->t = t;
    v->typed = typed;
    v->n = 0;
    v->nodes = (int *) Tcl_Alloc((n > 0 ? n : 1) * sizeof(int));
}

/* la structure de type t au chemin path du champ arg (path vide : le champ) */
static int
SLValOfArg(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, Tcl_Size arg,
	const char *path, Tcl_Size plen, TclType *t, int typed, SLVal *v)
{
    Tcl_DString ds;
    int ok;

    SLValSet(v, t, typed, SLFlatSize(t, 0));
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, path, plen);
    ok = SLMaterialize(interp, sig, p, arg, &ds, t, v, 0);
    Tcl_DStringFree(&ds);
    return ok;
}

/* $nom ou $nom(chemin) : un nom affecté, un nom de motif, un paramètre */
static int
SLValRef(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, const char *n0,
	Tcl_Size nl, const char *ps, Tcl_Size pl, SLVal *v)
{
    Tcl_Size arg;
    int k, off, in;
    TclType *t, *sub;

    for (k = p->nlet - 1; k >= 0; k--) {
	if ((Tcl_Size) strlen(p->letName[k]) == nl
		&& memcmp(p->letName[k], n0, (size_t) nl) == 0) {
	    const SLVal *lv = p->letVal[k];
	    int i;

	    if (ps == NULL) {
		SLValSet(v, lv->t, lv->typed, lv->n);
		for (i = 0; i < lv->n; i++) {
		    v->nodes[v->n++] = lv->nodes[i];
		}
		return 1;
	    }
	    /* $r(0) : seulement d'une structure typée (sinon le corps dit
	     * « variable isn't array ») */
	    if (!lv->typed || lv->t == NULL || lv->t->kind == TCLT_DOUBLE
		    || (sub = SLTypeAt(lv->t, ps, pl, &off)) == NULL) {
		return 0;
	    }
	    k = SLFlatSize(sub, 0);
	    SLValSet(v, sub, 1, k);
	    for (i = 0; i < k; i++) {
		v->nodes[v->n++] = lv->nodes[off + i];
	    }
	    return 1;
	}
    }
    for (k = 0; k < p->nal; k++) {
	if ((Tcl_Size) strlen(p->alName[k]) == nl
		&& memcmp(p->alName[k], n0, (size_t) nl) == 0) {
	    if (ps != NULL) {
		return 0;		/* (pas de $r(0) d'un motif) */
	    }
	    t = p->alT[k];
	    if (t->kind == TCLT_DOUBLE) {
		in = SLInputOf(interp, sig, p, p->alArg[k], p->alPath[k],
			(Tcl_Size) strlen(p->alPath[k]));
		if (in < 0) {
		    return 0;
		}
		SLValSet(v, t, 0, 1);
		v->nodes[v->n++] = SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
		return 1;
	    }
	    /* une partie d'un motif : une liste nue */
	    return SLValOfArg(interp, sig, p, p->alArg[k], p->alPath[k],
		    (Tcl_Size) strlen(p->alPath[k]), t, 0, v);
	}
    }
    if ((arg = SLArgOf(sig, n0, nl)) < 0) {
	return 0;
    }
    t = TclAnnotTypeOf(interp, sig->a[arg].typeText);
    if (t == NULL) {
	Tcl_ResetResult(interp);
	return 0;
    }
    if (ps == NULL) {
	if (t->kind == TCLT_DOUBLE) {
	    if ((in = SLInputOf(interp, sig, p, arg, NULL, 0)) < 0) {
		return 0;
	    }
	    SLValSet(v, t, 1, 1);
	    v->nodes[v->n++] = SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
	    return 1;
	}
	return SLFlatSize(t, 0) > 0
		&& SLValOfArg(interp, sig, p, arg, "", 0, t, 1, v);
    }
    if ((sub = SLTypeAt(t, ps, pl, &off)) == NULL) {
	return 0;
    }
    if (sub->kind == TCLT_DOUBLE) {
	if ((in = SLInputOf(interp, sig, p, arg, ps, pl)) < 0) {
	    return 0;
	}
	SLValSet(v, sub, 1, 1);
	v->nodes[v->n++] = SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
	return 1;
    }
    return SLValOfArg(interp, sig, p, arg, ps, pl, sub, 1, v);
}

/* le champ k de la signature de la procédure développée, par sa position */
static Tcl_Size
SLPosOf(const TclTypedSig *sig, Tcl_Size arg)
{
    Tcl_Size j;

    for (j = 0; j < sig->npos; j++) {
	if (sig->pos[j] == arg) {
	    return j;
	}
    }
    return -1;
}

static void
SLDepAdd(SLProg *p, Tcl_Obj *name, Namespace *ns, Command *cmd)
{
    int k;
    SLDep *d;

    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].ns == ns && strcmp(Tcl_GetString(p->dep[k].name),
		Tcl_GetString(name)) == 0) {
	    return;
	}
    }
    if (p->ndep == p->capDep) {
	p->capDep = p->capDep ? 2 * p->capDep : 4;
	p->dep = (SLDep *) Tcl_Realloc(p->dep, p->capDep * sizeof(SLDep));
    }
    d = &p->dep[p->ndep++];
    d->name = Tcl_DuplicateObj(name);
    Tcl_IncrRefCount(d->name);
    d->ns = ns;
    ns->refCount++;
    d->cmd = cmd;
    d->epoch = 0;
    if (cmd != NULL) {
	cmd->refCount++;
	d->epoch = cmd->cmdEpoch;
    }
}

/* les procédures développées sont-elles toujours celles que le corps
 * appellerait ? */
static int
SLDepsOk(Tcl_Interp *interp, const SLProg *p)
{
    Interp *iPtr = (Interp *) interp;
    int k;

    for (k = 0; k < p->ndep; k++) {
	const SLDep *d = &p->dep[k];
	Tcl_Command c;

	if (d->cmd != NULL && ((d->cmd->flags & CMD_DYING)
		|| d->cmd->cmdEpoch != d->epoch)) {
	    return 0;
	}
	if (d->ns->flags & (NS_DYING | NS_DEAD)) {
	    return 0;
	}
	if (iPtr->varFramePtr != NULL && iPtr->varFramePtr->nsPtr == d->ns) {
	    c = Tcl_GetCommandFromObj(interp, d->name);
	} else {
	    c = Tcl_FindCommand(interp, Tcl_GetString(d->name),
		    (Tcl_Namespace *) d->ns, 0);
	}
	if ((Command *) c != d->cmd) {
	    return 0;
	}
    }
    return 1;
}

/* v18m : le corps de la procédure compilé (son graphe de forme est alors
 * dans son bytecode), comme à son premier appel */
static void
SLProcCompiled(Tcl_Interp *interp, Proc *procPtr, const char *name)
{
    ByteCode *codePtr;

    ByteCodeGetInternalRep(procPtr->bodyPtr, &tclByteCodeType, codePtr);
    if (codePtr == NULL && procPtr->cmdPtr != NULL) {
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	(void) TclProcCompileProc(interp, procPtr, procPtr->bodyPtr,
		procPtr->cmdPtr->nsPtr, "body of proc", name);
	Tcl_RestoreInterpState(interp, st);
    }
}

/* l'appel de nameObj sur les valeurs args : f résolue, ses arguments
 * acceptés par sa liaison, f développée dans p (out : sa valeur) */
static int
SLCallCore(Tcl_Interp *interp, SLProg *p, Tcl_Obj *nameObj, int nargs,
	SLVal *args, SLVal *out)
{
    int k, i, ok = 0, *map = NULL;
    Tcl_Command cmd;
    Proc *cproc;
    TclTypedSig *csig;
    SLProg *cp;

    if (p->cdepth >= 8) {
	return 0;
    }
    cmd = Tcl_FindCommand(interp, Tcl_GetString(nameObj), p->cns, 0);
    SLDepAdd(p, nameObj, (Namespace *) p->cns, (Command *) cmd);
    if (cmd == NULL || TclGetOriginalCommand(cmd) != NULL
	    || (cproc = TclIsProc((Command *) cmd)) == NULL
	    || (csig = (TclTypedSig *) cproc->typedSig) == NULL
	    || csig->n <= 0 || csig->nopts > 0 || csig->vpos >= 0
	    || csig->rest || csig->npos != csig->n || csig->unfold != 0
	    || nargs != csig->npos) {
	return 0;
    }
    for (k = 0; k < csig->n; k++) {
	if (csig->a[k].isVar || csig->a[k].optKind != OPT_NONE) {
	    return 0;
	}
    }
    /* les arguments, acceptés par la liaison de f */
    for (k = 0; k < nargs; k++) {
	TypedArg *a = &csig->a[csig->pos[k]];
	TclType *ct = TclAnnotTypeOf(interp, a->typeText);
	SLVal *v = &args[k];

	if (ct == NULL) {
	    Tcl_ResetResult(interp);
	    return 0;
	}
	if (ct->kind == TCLT_DOUBLE) {
	    /* {double} simple : un flottant calculé ou un double simple */
	    if (ct->nominal || !SLAllPlain(ct, 0) || v->n != 1
		    || (v->t != NULL && (v->t->kind != TCLT_DOUBLE
		    || (v->t != ct && (v->t->nominal
		    || !SLAllPlain(v->t, 0)))))) {
		return 0;
	    }
	} else if (v->t == NULL || v->t->kind == TCLT_DOUBLE
		|| !SLAllPlain(ct, 0) || (v->typed ? v->t != ct
		: !SLSameShape(v->t, ct, 0))) {
	    return 0;
	}
    }
    /* f elle-même, en ligne droite */
    SLProcCompiled(interp, cproc, Tcl_GetString(nameObj));
    cp = SLGet(interp, csig, cproc->bodyPtr,
	    (Tcl_Namespace *) cproc->cmdPtr->nsPtr, p->gen, p->cdepth + 1);
    if (cp == NULL || !cp->ok || cp->retTp == NULL
	    || !SLAllPlain(cp->retTp, 0)
	    || (cp->retTp->kind == TCLT_DOUBLE && cp->retTp->nominal)) {
	return 0;
    }
    map = (int *) Tcl_Alloc((cp->nnode ? cp->nnode : 1) * sizeof(int));
    for (i = 0; i < cp->nnode; i++) {
	const SLNode *nd = &cp->node[i];

	if (nd->op == MD_VAR) {
	    const SLInput *ip = &cp->in[nd->a];
	    Tcl_Size j = SLPosOf(csig, ip->arg);
	    const SLVal *v;

	    if (j < 0) {
		goto done;
	    }
	    v = &args[j];
	    if (ip->path == NULL) {
		if (v->n != 1) {
		    goto done;
		}
		map[i] = v->nodes[0];
	    } else {
		TclType *ct = TclAnnotTypeOf(interp,
			csig->a[ip->arg].typeText);
		int off;

		if (ct == NULL || SLTypeAt(ct, ip->path,
			(Tcl_Size) strlen(ip->path), &off) == NULL
			|| off >= v->n) {
		    Tcl_ResetResult(interp);
		    goto done;
		}
		map[i] = v->nodes[off];
	    }
	} else if (nd->op == MD_CONST) {
	    map[i] = SLNodeGet(p, MD_CONST, 0, -1, -1, nd->k);
	} else {
	    map[i] = SLNodeGet(p, nd->op, nd->fn, map[nd->a],
		    nd->b >= 0 ? map[nd->b] : -1, 0.0);
	}
    }
    SLValSet(out, cp->retTp, 1, cp->nleaf);
    for (i = 0; i < cp->nleaf; i++) {
	out->nodes[out->n++] = map[cp->leaf[i].root];
    }
    for (i = 0; i < cp->ndep; i++) {
	SLDepAdd(p, cp->dep[i].name, cp->dep[i].ns, cp->dep[i].cmd);
    }
    ok = 1;
  done:
    Tcl_Free(map);
    return ok;
}





/* v18m : le nombre de feuilles flottantes d'une structure de forme fixe
 * (1 pour un double), ou -1 */
static int
SLFlatSize(const TclType *t, int depth)
{
    int n = 0, k, c;

    if (t == NULL || depth > 8) {
	return -1;
    }
    switch (t->kind) {
    case TCLT_DOUBLE:
	return 1;
    case TCLT_LIST:
	if (t->arity <= 0 || (c = SLFlatSize(t->elem, depth + 1)) <= 0
		|| t->arity * c > 4096) {
	    return -1;
	}
	return (int) t->arity * c;
    case TCLT_PRODUCT:
	if (t->nfields <= 0) {
	    return -1;
	}
	for (k = 0; k < t->nfields; k++) {
	    if ((c = SLFlatSize(t->fields[k].type, depth + 1)) <= 0
		    || (n += c) > 4096) {
		return -1;
	    }
	}
	return n;
    default:
	return -1;
    }
}

/* des doubles simples partout (ni double(32), ni prédicat, ni lien) : une
 * valeur nue de cette forme y entre sans changer */
static int
SLAllPlain(const TclType *t, int depth)
{
    int k;

    if (t == NULL || depth > 8 || t->binLink != NULL || t->pred != NULL) {
	return 0;
    }
    switch (t->kind) {
    case TCLT_DOUBLE:
	return !t->refine;
    case TCLT_LIST:
	return t->arity > 0 && SLAllPlain(t->elem, depth + 1);
    case TCLT_PRODUCT:
	if (t->nfields <= 0 || t->binTag != NULL) {
	    return 0;
	}
	for (k = 0; k < t->nfields; k++) {
	    if (!SLAllPlain(t->fields[k].type, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    default:
	return 0;
    }
}

static int
SLCount(const TclType *t)
{
    return (int) ((t->kind == TCLT_LIST) ? t->arity : t->nfields);
}

static TclType *
SLChild(const TclType *t, int k)
{
    return (t->kind == TCLT_LIST) ? t->elem : t->fields[k].type;
}

/* même forme : autant de feuilles, imbriquées de même (une liste de n et un
 * produit de n champs se valent : le retour typé les convertit) */
static int
SLSameShape(const TclType *a, const TclType *b, int depth)
{
    int k, n;

    if (a == NULL || b == NULL || depth > 8) {
	return 0;
    }
    if (a->kind == TCLT_DOUBLE || b->kind == TCLT_DOUBLE) {
	return a->kind == b->kind;
    }
    if (!((a->kind == TCLT_LIST && a->arity > 0)
	    || (a->kind == TCLT_PRODUCT && a->nfields > 0))
	    || !((b->kind == TCLT_LIST && b->arity > 0)
	    || (b->kind == TCLT_PRODUCT && b->nfields > 0))
	    || (n = SLCount(a)) != SLCount(b)) {
	return 0;
    }
    for (k = 0; k < n; k++) {
	if (!SLSameShape(SLChild(a, k), SLChild(b, k), depth + 1)) {
	    return 0;
	}
    }
    return 1;
}

/* le type au chemin path (rangs pour les listes, noms pour les produits)
 * dans t, et le rang de sa première feuille ; NULL si le chemin n'y est
 * pas */
static TclType *
SLTypeAt(TclType *t, const char *path, Tcl_Size len, int *offPtr)
{
    const char *q = path, *end = path + len;
    int off = 0;

    while (q < end) {
	const char *z = q;
	int k;

	while (z < end && *z != '.') {
	    z++;
	}
	if (z == q || t == NULL) {
	    return NULL;
	}
	if (t->kind == TCLT_LIST && t->arity > 0) {
	    Tcl_Size i = 0;
	    const char *c;
	    int c1 = SLFlatSize(t->elem, 0);

	    if ((q[0] == '0' && z - q > 1) || c1 <= 0) {
		return NULL;
	    }
	    for (c = q; c < z; c++) {
		if (!isdigit(UCHAR(*c)) || i > 100000) {
		    return NULL;
		}
		i = i * 10 + (*c - '0');
	    }
	    if (i >= t->arity) {
		return NULL;
	    }
	    off += (int) i * c1;
	    t = t->elem;
	} else if (t->kind == TCLT_PRODUCT && t->nfields > 0) {
	    for (k = 0; k < t->nfields; k++) {
		Tcl_Size fl;
		const char *f = Tcl_GetStringFromObj(t->fields[k].name, &fl);

		if (fl == z - q && memcmp(f, q, (size_t) fl) == 0) {
		    break;
		}
		off += SLFlatSize(t->fields[k].type, 0);
	    }
	    if (k == t->nfields) {
		return NULL;
	    }
	    t = t->fields[k].type;
	} else {
	    return NULL;
	}
	q = (z < end) ? z + 1 : z;
    }
    if (SLFlatSize(t, 0) <= 0) {
	return NULL;
    }
    *offPtr = off;
    return t;
}



/* un nom affectable par un renommage : ni un paramètre, ni un nom de motif,
 * ni deux fois dans la même affectation */
static int
SLLetName(TclTypedSig *sig, SLProg *p, const char *ls, const char *le,
	const char **names, const int *lens, int n)
{
    const char *q;
    int k;

    if (!(isalpha(UCHAR(*ls)) || *ls == '_') || n == 64) {
	return 0;
    }
    for (q = ls; q < le; q++) {
	if (!(isalnum(UCHAR(*q)) || *q == '_')) {
	    return 0;
	}
    }
    if (SLArgOf(sig, ls, le - ls) >= 0) {
	return 0;			/* un paramètre : pas un renommage */
    }
    for (k = 0; k < p->nal; k++) {
	if ((Tcl_Size) strlen(p->alName[k]) == le - ls
		&& memcmp(p->alName[k], ls, (size_t) (le - ls)) == 0) {
	    return 0;
	}
    }
    for (k = 0; k < n; k++) {
	if (lens[k] == le - ls && memcmp(names[k], ls,
		(size_t) (le - ls)) == 0) {
	    return 0;			/* (p,p) = … */
	}
    }
    return 1;
}




static void
SLFreeAny(void *p)
{
    SLFree((SLProg *) p);
}


/*
 * v18m : le graphe de forme d'un corps-expression, fait par l'analyseur
 * d'expr lui-même (Tcl_ParseExpr, la lecture du corps) à la compilation du
 * corps (tclCompile.c : TclTypedProcShapeAux, gardé en AuxData du
 * bytecode), indépendant des types : les instructions (MOTIF = VALEUR),
 * puis le tuple rendu ; des nœuds de calcul (partagés dans une même
 * instruction), des références symboliques ($x, $x(chemin)), des appels
 * ([f ...], leurs mots), des tuples. Ou bien, pourquoi il n'y en a pas
 * (why, et le morceau). La liaison typée (SLCompile) le parcourt à chaque
 * génération des types.
 */

enum {
    SH_INT = 100,		/* une constante entière (k, exacte) */
    SH_REF,			/* $name ou $name(path) */
    SH_CALL,			/* [name mot ...] : kids */
    SH_TUPLE,			/* ( , ) : kids */
    SH_PNAME,			/* un nom de motif */
    SH_POS			/* + unaire */
};

typedef struct SHNode {
    int op;			/* MD_CONST, MD_NEG, MD_ADD... MD_POW, MD_F1,
				 * MD_F2, SH_* */
    int fn;			/* MD_F1, MD_F2 : la fonction */
    int a, b;			/* les opérandes ; SH_CALL, SH_TUPLE : le
				 * premier dans kid[] */
    int n;			/* SH_CALL, SH_TUPLE : leur nombre */
    double k;
    Tcl_Obj *name;		/* SH_REF, SH_CALL, SH_PNAME */
    Tcl_Obj *path;		/* SH_REF : le chemin, ou NULL */
    Tcl_Obj *text;		/* le texte (diagnostics, rapport), ou NULL :
				 * alors la forme canonique de tree, faite au
				 * besoin */
    Tcl_Obj *tree;		/* le sous-arbre canonique, ou NULL */
} SHNode;

typedef struct SLShape {
    size_t refCount;
    int ok;
    const char *why;
    Tcl_Obj *whyPart;
    int nnode, capNode;
    SHNode *node;
    int nkid, capKid;
    int *kid;
    int nstmt;
    int stmtPat[16], stmtVal[16];
    Tcl_Obj *stmtText[16];
    int result;
    int scope;			/* (construction : le numéro de
				 * l'instruction courante) */
    Tcl_HashTable keys;		/* (construction : un sous-arbre canonique,
				 * dans son instruction -> son nœud) */
    int keysInit;
} SLShape;

static Tcl_Obj *CEParseTok(Tcl_Interp *interp, Tcl_Token *t, int bare,
	int depth);
static int CEFormat(Tcl_Interp *interp, Tcl_Obj *t, Tcl_Obj *out, int bare,
	int depth);
static Tcl_Obj *CENumber(const char *s, Tcl_Size len);
static int SHFromTree(Tcl_Interp *interp, struct SLShape *sh, Tcl_Obj *t,
	int depth);
static int SHShorthand(Tcl_Interp *interp, struct SLShape *sh,
	const char *s, Tcl_Size len);

#define SH_WHY_STMT "this statement is neither a tuple assignment " \
	"PATTERN = $param nor a renaming NAME = float expression (or a " \
	"tuple of them)"
#define SH_WHY_PART "this part is not a float computation on cells or " \
	"{double} arguments"

static void
SHRelease(SLShape *sh)
{
    int k;

    if (sh == NULL || --sh->refCount > 0) {
	return;
    }
    for (k = 0; k < sh->nnode; k++) {
	DecrIf(sh->node[k].name);
	DecrIf(sh->node[k].path);
	DecrIf(sh->node[k].text);
	DecrIf(sh->node[k].tree);
    }
    for (k = 0; k < sh->nstmt; k++) {
	DecrIf(sh->stmtText[k]);
    }
    DecrIf(sh->whyPart);
    if (sh->keysInit) {
	Tcl_DeleteHashTable(&sh->keys);
    }
    if (sh->node != NULL) {
	Tcl_Free(sh->node);
    }
    if (sh->kid != NULL) {
	Tcl_Free(sh->kid);
    }
    Tcl_Free(sh);
}

static int
SHFail(SLShape *sh, const char *why, const char *s, Tcl_Size len)
{
    if (sh->why == NULL) {
	sh->why = why;
	sh->whyPart = Tcl_NewStringObj(s, len);
	Tcl_IncrRefCount(sh->whyPart);
    }
    return -1;
}


/* un nœud (partagé avec un nœud identique de la même instruction) ; kids :
 * les enfants de SH_CALL, SH_TUPLE */
static int
SHNew(SLShape *sh, int op, int fn, int a, int b, double k, Tcl_Obj *name,
	Tcl_Obj *path, const int *kids, int n, const char *s, Tcl_Size len)
{
    int j;
    SHNode *nd;

    /* (name, path : une référence propre, peut-être la seule) */
    if (name != NULL) {
	Tcl_IncrRefCount(name);
    }
    if (path != NULL) {
	Tcl_IncrRefCount(path);
    }
    if (sh->nnode == sh->capNode) {
	sh->capNode = sh->capNode ? 2 * sh->capNode : 32;
	sh->node = (SHNode *) Tcl_Realloc(sh->node,
		sh->capNode * sizeof(SHNode));
    }
    nd = &sh->node[sh->nnode];
    memset(nd, 0, sizeof(*nd));
    nd->op = op;
    nd->fn = fn;
    nd->a = a;
    nd->b = b;
    nd->k = k;
    nd->n = n;
    if (n > 0) {
	if (sh->nkid + n > sh->capKid) {
	    sh->capKid = 2 * (sh->nkid + n) + 16;
	    sh->kid = (int *) Tcl_Realloc(sh->kid, sh->capKid * sizeof(int));
	}
	nd->a = sh->nkid;
	for (j = 0; j < n; j++) {
	    sh->kid[sh->nkid++] = kids[j];
	}
    }
    nd->name = name;
    nd->path = path;
    if (s != NULL) {
	nd->text = Tcl_NewStringObj(s, len);
	Tcl_IncrRefCount(nd->text);
    }
    return sh->nnode++;
}

/* les opérandes (jetons SUB_EXPR) qui suivent l'opérateur op, jusqu'à end */
static int
SHOperands(Tcl_Token *op, Tcl_Token *end, Tcl_Token **ops, int max)
{
    Tcl_Token *q = op + 1;
    int n = 0;

    while (q < end) {
	if (q->type != TCL_TOKEN_SUB_EXPR || n == max) {
	    return -1;
	}
	ops[n++] = q;
	q += q->numComponents + 1;
    }
    return n;
}



/* [ ( E ) ] : une commande qui n'est que le raccourci ; le texte ( E ), ou
 * NULL */
static const char *
SHShorthandCmd(Tcl_Interp *interp, const char *s, Tcl_Size len,
	Tcl_Size *lenPtr)
{
    Tcl_Parse parse;
    const char *r = NULL, *end;
    Tcl_InterpState st;
    int code;

    if (len < 2 || s[0] != '[' || s[len - 1] != ']') {
	return NULL;
    }
    /* (avec l'interpréteur : un [( … )] d'un mot s'analyse par expr) */
    st = Tcl_SaveInterpState(interp, TCL_OK);
    code = Tcl_ParseCommand(interp, s + 1, len - 2, 1, &parse);
    Tcl_RestoreInterpState(interp, st);
    if (code != TCL_OK) {
	return NULL;
    }
    end = parse.commandStart + parse.commandSize;
    if (parse.numWords == 1 && parse.tokenPtr[0].type == TCL_TOKEN_WORD
	    && parse.tokenPtr[0].numComponents == 1
	    && parse.tokenPtr[1].type == TCL_TOKEN_SUB_EXPR
	    && TclParseAllWhiteSpace(end, (s + len - 1) - end)
		== (s + len - 1) - end) {
	r = parse.tokenPtr[1].start;
	*lenPtr = parse.tokenPtr[1].size;
    }
    Tcl_FreeParse(&parse);
    return r;
}

/* un mot d'un appel (Tcl_ParseCommand) : $x, $x(chemin), [f ...], un
 * nombre */
static int
SHWord(Tcl_Interp *interp, SLShape *sh, Tcl_Token *w)
{
    Tcl_Token *c = w + 1;

    if ((w->type != TCL_TOKEN_WORD && w->type != TCL_TOKEN_SIMPLE_WORD)
	    || w->numComponents < 1) {
	return SHFail(sh, SH_WHY_PART, w->start, w->size);
    }
    if (w->type == TCL_TOKEN_SIMPLE_WORD && c->type == TCL_TOKEN_TEXT) {
	Tcl_Obj *o = Tcl_NewStringObj(c->start, c->size);
	void *ptr;
	int type, r = -1;

	Tcl_IncrRefCount(o);
	if (Tcl_GetNumberFromObj(NULL, o, &ptr, &type) == TCL_OK
		&& type == TCL_NUMBER_DOUBLE && !isnan(*(double *) ptr)
		&& !isinf(*(double *) ptr)) {
	    r = SHNew(sh, MD_CONST, 0, -1, -1, *(double *) ptr, NULL, NULL,
		    NULL, 0, w->start, w->size);
	} else {
	    SHFail(sh, SH_WHY_PART, w->start, w->size);
	}
	Tcl_DecrRefCount(o);
	return r;
    }
    if (w->numComponents == 1 && c->type == TCL_TOKEN_SUB_EXPR
	    && c->size >= 4 && c->start[0] == '[' && c->start[1] == '(') {
	/* [( E )] dans un mot : le texte ( E ) entre les crochets */
	return SHShorthand(interp, sh, c->start + 1, c->size - 2);
    }
    if (w->numComponents == 1 || (c->type == TCL_TOKEN_VARIABLE
	    && (int) c->numComponents + 1 == (int) w->numComponents)) {
	/* un seul morceau : une variable, ou une commande */
	Tcl_Token fake;

	if (c->type == TCL_TOKEN_VARIABLE || c->type == TCL_TOKEN_COMMAND) {
	    /* comme un opérande d'expr : le jeton, dans un SUB_EXPR */
	    Tcl_Token buf[8];
	    int nc = (int) c->numComponents + 1, k;

	    if (nc > 7) {
		return SHFail(sh, SH_WHY_PART, w->start, w->size);
	    }
	    fake.type = TCL_TOKEN_SUB_EXPR;
	    fake.start = w->start;
	    fake.size = w->size;
	    fake.numComponents = nc;
	    buf[0] = fake;
	    for (k = 0; k < nc; k++) {
		buf[k + 1] = c[k];
	    }
	    {
		/* son arbre canonique, puis son nœud */
		Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
		Tcl_Obj *t = CEParseTok(interp, buf, 0, 0);
		int r;

		Tcl_RestoreInterpState(interp, st);
		if (t == NULL) {
		    return SHFail(sh, SH_WHY_PART, w->start, w->size);
		}
		Tcl_IncrRefCount(t);
		r = SHFromTree(interp, sh, t, 0);
		Tcl_DecrRefCount(t);
		return r;
	    }
	}
    }
    return SHFail(sh, SH_WHY_PART, w->start, w->size);
}

/* [f mot ...] (s le crochet ouvrant, len jusqu'au fermant compris) */
static int
SHCall(Tcl_Interp *interp, SLShape *sh, const char *s, Tcl_Size len)
{
    Tcl_Parse parse;
    Tcl_Token *w;
    int kids[16], n = 0, k, r = -1;
    Tcl_Obj *name;

    if (len < 2 || s[0] != '[' || s[len - 1] != ']') {
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    {
	/* (avec l'interpréteur : un [( … )] d'un mot s'analyse par expr) */
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
	int code = Tcl_ParseCommand(interp, s + 1, len - 2, 1, &parse);

	Tcl_RestoreInterpState(interp, st);
	if (code != TCL_OK) {
	    return SHFail(sh, SH_WHY_PART, s, len);
	}
    }
    /* une seule commande, tout le texte */
    if (parse.numWords < 1 || parse.numWords > 17
	    || TclParseAllWhiteSpace(parse.commandStart + parse.commandSize,
		(s + len - 1) - (parse.commandStart + parse.commandSize))
		!= (s + len - 1) - (parse.commandStart + parse.commandSize)) {
	Tcl_FreeParse(&parse);
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    w = parse.tokenPtr;
    if (w->type != TCL_TOKEN_SIMPLE_WORD || w[1].type != TCL_TOKEN_TEXT) {
	Tcl_FreeParse(&parse);
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    for (k = 0; k < w[1].size; k++) {
	char ch = w[1].start[k];

	if (!(isalnum(UCHAR(ch)) || ch == '_' || ch == ':')) {
	    Tcl_FreeParse(&parse);
	    return SHFail(sh, SH_WHY_PART, s, len);
	}
    }
    name = Tcl_NewStringObj(w[1].start, w[1].size);
    Tcl_IncrRefCount(name);
    w += w->numComponents + 1;
    for (k = 1; k < parse.numWords; k++) {
	if ((kids[n++] = SHWord(interp, sh, w)) < 0) {
	    goto done;
	}
	w += w->numComponents + 1;
    }
    r = SHNew(sh, SH_CALL, 0, -1, -1, 0.0, name, NULL, kids, n, s, len);
  done:
    Tcl_DecrRefCount(name);
    Tcl_FreeParse(&parse);
    return r;
}




/* la forme canonique d'un sous-arbre (diagnostics), ou son texte */
static Tcl_Obj *
SHTreeText(Tcl_Interp *interp, Tcl_Obj *t, int bare)
{
    Tcl_Obj *out = Tcl_NewObj();
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

    if (CEFormat(interp, t, out, bare, 0) != TCL_OK) {
	Tcl_SetObjLength(out, 0);
	Tcl_AppendObjToObj(out, t);
    }
    Tcl_RestoreInterpState(interp, st);
    return out;
}

static int
SHFailTree(Tcl_Interp *interp, SLShape *sh, const char *why, Tcl_Obj *t)
{
    if (sh->why == NULL) {
	sh->why = why;
	sh->whyPart = SHTreeText(interp, t, 0);
	Tcl_IncrRefCount(sh->whyPart);
    }
    return -1;
}

static int SHFromTree(Tcl_Interp *interp, SLShape *sh, Tcl_Obj *t,
	int depth);

/* le texte d'un nœud : le sien, ou la forme canonique de son sous-arbre
 * (faite au besoin, gardée) */
static Tcl_Obj *
SHNodeText(Tcl_Interp *interp, SHNode *nd)
{
    if (nd->text == NULL) {
	nd->text = (nd->tree != NULL) ? SHTreeText(interp, nd->tree, 0)
		: Tcl_NewObj();
	Tcl_IncrRefCount(nd->text);
    }
    return nd->text;
}

/* les éléments d'une chaîne de « , » (arguments, éléments d'un tuple) */
static int
SHFlatChain(Tcl_Obj *t, Tcl_Obj **out, int max, int *n)
{
    Tcl_Obj **ev;
    Tcl_Size len;

    if (Tcl_ListObjGetElements(NULL, t, &len, &ev) != TCL_OK) {
	return 0;
    }
    if (len == 0) {
	return 1;			/* rien : f() */
    }
    if (len == 3 && strcmp(Tcl_GetString(ev[1]), ",") == 0) {
	if (!SHFlatChain(ev[0], out, max, n)) {
	    return 0;
	}
	if (*n == max) {
	    return 0;
	}
	out[(*n)++] = ev[2];
	return 1;
    }
    if (*n == max) {
	return 0;
    }
    out[(*n)++] = t;
    return 1;
}

/* le texte ( E ) : son arbre canonique, puis son nœud */
static int
SHShorthand(Tcl_Interp *interp, SLShape *sh, const char *s, Tcl_Size len)
{
    Tcl_Parse parse;
    Tcl_Obj *t;
    int r;
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

    if (len < 2 || s[0] != '(' || s[len - 1] != ')'
	    || Tcl_ParseExpr(interp, s, len, &parse) != TCL_OK) {
	Tcl_RestoreInterpState(interp, st);
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    t = (parse.numTokens > 0) ? CEParseTok(interp, parse.tokenPtr, 0, 0)
	    : NULL;
    Tcl_FreeParse(&parse);
    Tcl_RestoreInterpState(interp, st);
    if (t == NULL) {
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    Tcl_IncrRefCount(t);
    r = SHFromTree(interp, sh, t, 0);
    Tcl_DecrRefCount(t);
    return r;
}

/*
 * Un sous-arbre canonique : son nœud du graphe de forme. Deux sous-arbres
 * de même forme canonique, dans la même instruction, sont le même nœud
 * (une table de hachage, la forme canonique pour clé ; une instruction
 * suivante peut renommer : $s n'y désigne plus la même valeur).
 */
/* (un morceau de clé, sans Tcl_ObjPrintf : coûteux) */
#define SH_KEYF(key, ...) \
    do {								\
	char kb_[64];							\
	snprintf(kb_, sizeof(kb_), __VA_ARGS__);			\
	Tcl_AppendToObj(key, kb_, -1);					\
    } while (0)

/* (une clé déjà vue : son nœud) */
#define SH_FIND_OR(key) \
    do {								\
	Tcl_HashEntry *h2 = Tcl_FindHashEntry(&sh->keys, Tcl_GetString(key)); \
	if (h2 != NULL) {						\
	    Tcl_DecrRefCount(key);					\
	    return PTR2INT(Tcl_GetHashValue(h2));			\
	}								\
    } while (0)

static int
SHFromTree(Tcl_Interp *interp, SLShape *sh, Tcl_Obj *t, int depth)
{
    Tcl_Obj **ev, *key;
    Tcl_Size n, tl;
    Tcl_HashEntry *h;
    const char *tx;
    int isNew, r = -1;

    if (depth > 200 || Tcl_ListObjGetElements(NULL, t, &n, &ev) != TCL_OK) {
	return SHFailTree(interp, sh, SH_WHY_PART, t);
    }
    {
	char kb[24];

	snprintf(kb, sizeof(kb), "%d|", sh->scope);
	key = Tcl_NewStringObj(kb, -1);
    }
    Tcl_IncrRefCount(key);
    if (n == 1) {
	/* une feuille : son texte canonique */
	tx = Tcl_GetStringFromObj(t, &tl);
	while (tl > 0 && isspace(UCHAR(*tx))) {
	    tx++;
	    tl--;
	}
	while (tl > 0 && isspace(UCHAR(tx[tl - 1]))) {
	    tl--;
	}
	/* (la clé d'une feuille : son texte canonique) */
	Tcl_AppendToObj(key, "L", 1);
	Tcl_AppendToObj(key, tx, tl);
	if ((h = Tcl_FindHashEntry(&sh->keys, Tcl_GetString(key))) != NULL) {
	    Tcl_DecrRefCount(key);
	    return PTR2INT(Tcl_GetHashValue(h));
	}
	if (tl > 3 && tx[0] == '$' && tx[1] == '{' && tx[tl - 1] == '}') {
	    /* ${x}, ${x(chemin)} */
	    const char *nm = tx + 2, *e = tx + tl - 1, *par;
	    Tcl_Obj *path = NULL;

	    par = (const char *) memchr(nm, '(', (size_t) (e - nm));
	    if (par != NULL) {
		if (e[-1] != ')') {
		    goto bad;
		}
		path = Tcl_NewStringObj(par + 1, (e - 1) - (par + 1));
		e = par;
	    }
	    r = SHNew(sh, SH_REF, 0, -1, -1, 0.0, Tcl_NewStringObj(nm, e - nm),
		    path, NULL, 0, tx, tl);
	} else if (tl > 4 && tx[0] == '"' && tx[1] == '[' && tx[tl - 1] == '"'
		&& tx[tl - 2] == ']') {
	    /* "[f ...]" : un appel ; "[( E )]" : le raccourci */
	    const char *e;
	    Tcl_Size el;

	    if (tx[2] == '(' && tx[tl - 3] == ')') {
		/* [( E )] : comme l'analyseur d'expr, le crochet suivi de la
		 * parenthèse (sans blanc) */
		r = SHShorthand(interp, sh, tx + 2, tl - 4);
	    } else if ((e = SHShorthandCmd(interp, tx + 1, tl - 2, &el))
		    != NULL) {
		r = SHShorthand(interp, sh, e, el);
	    } else {
		r = SHCall(interp, sh, tx + 1, tl - 2);
	    }
	} else if (tl > 0 && tx[0] != '{' && tx[0] != '"') {
	    /* un nombre : double, ou entier exact */
	    Tcl_Obj *o = Tcl_NewStringObj(tx, tl);
	    void *ptr;
	    int type;

	    Tcl_IncrRefCount(o);
	    if (Tcl_GetNumberFromObj(NULL, o, &ptr, &type) == TCL_OK) {
		if (type == TCL_NUMBER_DOUBLE && !isnan(*(double *) ptr)) {
		    r = SHNew(sh, MD_CONST, 0, -1, -1, *(double *) ptr, NULL,
			    NULL, NULL, 0, tx, tl);
		} else if (type == TCL_NUMBER_INT
			&& *(Tcl_WideInt *) ptr <= M_EXACT
			&& *(Tcl_WideInt *) ptr >= -M_EXACT) {
		    r = SHNew(sh, SH_INT, 0, -1, -1,
			    (double) *(Tcl_WideInt *) ptr, NULL, NULL, NULL, 0,
			    tx, tl);
		}
	    }
	    Tcl_DecrRefCount(o);
	}
	if (r < 0) {
	    goto bad;
	}
	goto done;
    }
    if (n == 3) {
	Tcl_Size ol, ln;
	const char *op = Tcl_GetStringFromObj(ev[1], &ol);
	Tcl_Obj *args[16];
	int na = 0, kids[16], k, a, b;

	if (Tcl_ListObjLength(NULL, ev[0], &ln) == TCL_OK && ln == 0) {
	    /* unaire, liste, fonction */
	    if (ol == 1 && (op[0] == '-' || op[0] == '+')) {
		if ((a = SHFromTree(interp, sh, ev[2], depth + 1)) < 0) {
		    goto fail;
		}
		SH_KEYF(key, "U%c|%d", op[0], a);
		SH_FIND_OR(key);
		r = SHNew(sh, op[0] == '-' ? (int) MD_NEG : (int) SH_POS, 0,
			a, -1, 0.0, NULL, NULL, NULL, 0, NULL, 0);
		goto made;
	    }
	    if (!SHFlatChain(ev[2], args, 16, &na)) {
		goto bad;
	    }
	    if (ol == 2 && strcmp(op, "()") == 0) {
		Tcl_AppendToObj(key, "T", 1);
		for (k = 0; k < na; k++) {
		    if ((kids[k] = SHFromTree(interp, sh, args[k], depth + 1))
			    < 0) {
			goto fail;
		    }
		    SH_KEYF(key, "|%d", kids[k]);
		}
		SH_FIND_OR(key);
		r = SHNew(sh, SH_TUPLE, 0, -1, -1, 0.0, NULL, NULL, kids, na,
			NULL, 0);
		goto made;
	    } else {
		int f, fn = -1;

		for (f = 0; mapFuncs[f].name; f++) {
		    if ((Tcl_Size) strlen(mapFuncs[f].name) == ol
			    && strcmp(mapFuncs[f].name, op) == 0) {
			fn = mapFuncs[f].fn;
			break;
		    }
		}
		switch (fn) {
		case MF_SQRT: case MF_SIN: case MF_COS: case MF_TAN:
		case MF_ASIN: case MF_ACOS: case MF_ATAN: case MF_SINH:
		case MF_COSH: case MF_TANH: case MF_EXP: case MF_LOG:
		case MF_LOG10: case MF_FLOOR: case MF_CEIL: case MF_DOUBLE:
		case MF_ABS:
		    if (na != 1) {
			goto bad;
		    }
		    if ((a = SHFromTree(interp, sh, args[0], depth + 1)) < 0) {
			goto fail;
		    }
		    b = -1;
		    break;
		case MF_POWF: case MF_ATAN2: case MF_FMOD: case MF_HYPOT:
		    if (na != 2) {
			goto bad;
		    }
		    if ((a = SHFromTree(interp, sh, args[0], depth + 1)) < 0
			    || (b = SHFromTree(interp, sh, args[1], depth + 1))
			    < 0) {
			goto fail;
		    }
		    break;
		default:
		    goto bad;
		}
		SH_KEYF(key, "F%d|%d|%d", fn, a, b);
		SH_FIND_OR(key);
		r = SHNew(sh, b < 0 ? MD_F1 : MD_F2, fn, a, b, 0.0, NULL,
			NULL, NULL, 0, NULL, 0);
		goto made;
	    }
	}
	if ((ol == 1 && strchr("+-*/", op[0]) != NULL)
		|| (ol == 2 && op[0] == '*' && op[1] == '*')) {
	    int mop = (ol == 2) ? MD_POW : op[0] == '+' ? MD_ADD
		    : op[0] == '-' ? MD_SUB : op[0] == '*' ? MD_MUL : MD_DIV;

	    if ((a = SHFromTree(interp, sh, ev[0], depth + 1)) < 0
		    || (b = SHFromTree(interp, sh, ev[2], depth + 1)) < 0) {
		goto fail;
	    }
	    SH_KEYF(key, "B%d|%d|%d", mop, a, b);
	    SH_FIND_OR(key);
	    r = SHNew(sh, mop, 0, a, b, 0.0, NULL, NULL, NULL, 0, NULL, 0);
	    goto made;
	}
    }
  bad:
    Tcl_DecrRefCount(key);
    return SHFailTree(interp, sh, SH_WHY_PART, t);
  fail:
    Tcl_DecrRefCount(key);
    return -1;
  made:
    if (r >= 0) {
	/* (le sous-arbre, pour sa forme canonique au besoin) */
	sh->node[r].tree = t;
	Tcl_IncrRefCount(t);
    }
  done:
    if (r >= 0) {
	h = Tcl_CreateHashEntry(&sh->keys, Tcl_GetString(key), &isNew);
	Tcl_SetHashValue(h, INT2PTR(r));
    }
    Tcl_DecrRefCount(key);
    return r;
}

/* un motif de l'arbre : un nom nu, ou un tuple de motifs */
static int
SHPatternTree(Tcl_Interp *interp, SLShape *sh, Tcl_Obj *t, int depth)
{
    Tcl_Obj **ev, *args[64];
    Tcl_Size n, ln, tl;
    const char *tx;
    int na = 0, k, kids[64];

    if (depth > 8 || Tcl_ListObjGetElements(NULL, t, &n, &ev) != TCL_OK) {
	return -1;
    }
    if (n == 1) {
	tx = Tcl_GetStringFromObj(ev[0], &tl);
	if (tl == 0 || isdigit(UCHAR(tx[0]))) {
	    return -1;
	}
	for (k = 0; k < tl; k++) {
	    if (!(isalnum(UCHAR(tx[k])) || tx[k] == '_')) {
		return -1;
	    }
	}
	return SHNew(sh, SH_PNAME, 0, -1, -1, 0.0, Tcl_NewStringObj(tx, tl),
		NULL, NULL, 0, tx, tl);
    }
    if (n == 3 && Tcl_ListObjLength(NULL, ev[0], &ln) == TCL_OK && ln == 0
	    && strcmp(Tcl_GetString(ev[1]), "()") == 0
	    && SHFlatChain(ev[2], args, 64, &na) && na >= 2) {
	Tcl_Obj *text;
	int r;

	for (k = 0; k < na; k++) {
	    if ((kids[k] = SHPatternTree(interp, sh, args[k], depth + 1)) < 0) {
		return -1;
	    }
	}
	(void) text;
	r = SHNew(sh, SH_TUPLE, 0, -1, -1, 0.0, NULL, NULL, kids, na,
		NULL, 0);
	sh->node[r].tree = t;		/* (sa forme, au besoin) */
	Tcl_IncrRefCount(t);
	return r;
    }
    (void) interp;
    return -1;
}

/* les instructions d'une chaîne de « ; » (de gauche à droite) */
static int
SHFlatSemi(Tcl_Obj *t, Tcl_Obj **out, int max, int *n)
{
    Tcl_Obj **ev;
    Tcl_Size len;

    if (Tcl_ListObjGetElements(NULL, t, &len, &ev) != TCL_OK) {
	return 0;
    }
    if (len == 3 && strcmp(Tcl_GetString(ev[1]), ";") == 0) {
	if (!SHFlatSemi(ev[0], out, max, n) || *n == max) {
	    return 0;
	}
	out[(*n)++] = ev[2];
	return 1;
    }
    if (*n == max) {
	return 0;
    }
    out[(*n)++] = t;
    return 1;
}

/* le graphe de forme d'un corps ( … ), depuis son arbre canonique */
static SLShape *
SHBuild(Tcl_Interp *interp, const char *script, Tcl_Size len)
{
    SLShape *sh = (SLShape *) Tcl_Alloc(sizeof(SLShape));
    Tcl_Parse parse;
    Tcl_Obj *tree = NULL, *parts[17];
    int np = 0, k;
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

    memset(sh, 0, sizeof(SLShape));
    sh->refCount = 1;
    sh->result = -1;
    Tcl_InitHashTable(&sh->keys, TCL_STRING_KEYS);
    sh->keysInit = 1;
    if (Tcl_ParseExpr(interp, script, len, &parse) != TCL_OK) {
	Tcl_RestoreInterpState(interp, st);
	sh->why = "the body is not one parenthesized expression";
	return sh;
    }
    if (parse.numTokens > 0) {
	tree = CEParseTok(interp, parse.tokenPtr, 0, 0);
    }
    if (tree == NULL) {
	/* hors de la forme canonique : le morceau, dans le message */
	sh->why = SH_WHY_PART;
	sh->whyPart = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(sh->whyPart);
	Tcl_FreeParse(&parse);
	Tcl_RestoreInterpState(interp, st);
	return sh;
    }
    Tcl_FreeParse(&parse);
    Tcl_RestoreInterpState(interp, st);
    Tcl_IncrRefCount(tree);
    if (!SHFlatSemi(tree, parts, 17, &np)) {
	sh->why = "too many statements";
	goto done;
    }
    for (k = 0; k < np - 1; k++) {
	Tcl_Obj **ev;
	Tcl_Size n;
	int pat, val;

	sh->scope = k;
	if (Tcl_ListObjGetElements(NULL, parts[k], &n, &ev) != TCL_OK
		|| n != 3 || strcmp(Tcl_GetString(ev[1]), "=") != 0
		|| (pat = SHPatternTree(interp, sh, ev[0], 0)) < 0) {
	    SHFailTree(interp, sh, SH_WHY_STMT, parts[k]);
	    goto done;
	}
	if ((val = SHFromTree(interp, sh, ev[2], 0)) < 0) {
	    if (sh->why == NULL) {
		SHFailTree(interp, sh, SH_WHY_STMT, parts[k]);
	    }
	    goto done;
	}
	sh->stmtPat[sh->nstmt] = pat;
	sh->stmtVal[sh->nstmt] = val;
	sh->stmtText[sh->nstmt] = parts[k];	/* (l'arbre : sa forme, au
						 * besoin) */
	Tcl_IncrRefCount(parts[k]);
	sh->nstmt++;
    }
    sh->scope = np - 1;
    if ((sh->result = SHFromTree(interp, sh, parts[np - 1], 0)) >= 0) {
	sh->ok = 1;
    }
  done:
    Tcl_DecrRefCount(tree);
    return sh;
}

static void *
SHAuxDup(void *cd)
{
    ((SLShape *) cd)->refCount++;
    return cd;
}

static void
SHAuxFree(void *cd)
{
    SHRelease((SLShape *) cd);
}

static const AuxDataType slShapeAuxType = {
    "typedStraightShape", SHAuxDup, SHAuxFree, NULL, NULL
};

/* (tclCompile.c) : l'expression script..numBytes est-elle tout le corps
 * d'une procédure typée ? Son graphe de forme, en AuxData */
void
TclTypedProcShapeAux(Tcl_Interp *interp, const char *script,
	Tcl_Size numBytes, CompileEnv *envPtr)
{
    const char *s = envPtr->source, *e = s + envPtr->numSrcBytes;

    while (s < e && isspace(UCHAR(*s))) {
	s++;
    }
    while (e > s && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (s != script || e != script + numBytes) {
	return;				/* une partie du corps */
    }
    (void) TclCreateAuxData(SHBuild(interp, script, numBytes),
	    &slShapeAuxType, envPtr);
}

/* le graphe de forme du corps : celui que la compilation du corps a gardé
 * dans son bytecode (une référence). Sans lui, le corps n'a pas été
 * compilé comme une expression (des blancs après la parenthèse fermante,
 * par exemple : le corps échouerait) : pas de ligne droite. */
static SLShape *
SHOf(TCL_UNUSED(Tcl_Interp *), Tcl_Obj *bodyPtr)
{
    ByteCode *codePtr;
    Tcl_Size k;
    SLShape *sh;

    ByteCodeGetInternalRep(bodyPtr, &tclByteCodeType, codePtr);
    if (codePtr != NULL) {
	for (k = 0; k < codePtr->numAuxDataItems; k++) {
	    if (codePtr->auxDataArrayPtr[k].type == &slShapeAuxType) {
		sh = (SLShape *) codePtr->auxDataArrayPtr[k].clientData;
		sh->refCount++;
		return sh;
	    }
	}
    }
    sh = (SLShape *) Tcl_Alloc(sizeof(SLShape));
    memset(sh, 0, sizeof(SLShape));
    sh->refCount = 1;
    sh->why = "the body is not one parenthesized expression";
    return sh;
}

/* --- la liaison typée du graphe de forme ------------------------------- */

static int SHMatch(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p,
	SLShape *sh, int x, TclType *t, int depth);

/* un flottant : son nœud, *typ 1 (flottant) ou 0 (constante entière),
 * comme MDType ; -1 hors du sous-ensemble */
static int
SHScalar(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int x, int *typ, int depth)
{
    SHNode *nd = &sh->node[x];
    int a, b, ta, tb;

    *typ = 1;
    if (depth > 64) {
	return -1;
    }
    switch (nd->op) {
    case MD_CONST:
	return SLNodeGet(p, MD_CONST, 0, -1, -1, nd->k);
    case SH_INT:
	*typ = 0;
	return SLNodeGet(p, MD_CONST, 0, -1, -1, nd->k);
    case SH_REF: {
	Tcl_Size nl, pl = 0, arg;
	const char *nm = Tcl_GetStringFromObj(nd->name, &nl);
	const char *ps = nd->path ? Tcl_GetStringFromObj(nd->path, &pl)
		: NULL;
	int k, in;
	SLVal v;

	for (k = p->nlet - 1; k >= 0; k--) {
	    if ((Tcl_Size) strlen(p->letName[k]) == nl
		    && memcmp(p->letName[k], nm, (size_t) nl) == 0) {
		break;
	    }
	}
	if (k >= 0) {
	    int r = -1;

	    memset(&v, 0, sizeof(v));
	    if (SLValRef(interp, sig, p, nm, nl, ps, pl, &v) && v.n == 1
		    && (v.t == NULL || v.t->kind == TCLT_DOUBLE)) {
		r = v.nodes[0];
	    }
	    if (v.nodes != NULL) {
		Tcl_Free(v.nodes);
	    }
	    return r;
	}
	for (k = 0; k < p->nal; k++) {
	    if ((Tcl_Size) strlen(p->alName[k]) == nl
		    && memcmp(p->alName[k], nm, (size_t) nl) == 0) {
		break;
	    }
	}
	if (k < p->nal) {
	    /* (le corps ne lit pas $r(0) d'un motif) */
	    if (ps != NULL || p->alT[k]->kind != TCLT_DOUBLE) {
		return -1;
	    }
	    in = SLInputOf(interp, sig, p, p->alArg[k], p->alPath[k],
		    (Tcl_Size) strlen(p->alPath[k]));
	} else {
	    if ((arg = SLArgOf(sig, nm, nl)) < 0) {
		return -1;
	    }
	    in = SLInputOf(interp, sig, p, arg, ps, pl);
	}
	return (in < 0) ? -1 : SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
    }
    case SH_CALL: {
	SLVal v;
	int r = -1;

	memset(&v, 0, sizeof(v));
	if (SHWhole(interp, sig, p, sh, x, &v) && v.n == 1
		&& (v.t == NULL || v.t->kind == TCLT_DOUBLE)) {
	    r = v.nodes[0];
	}
	if (v.nodes != NULL) {
	    Tcl_Free(v.nodes);
	}
	return r;
    }
    case SH_POS:
    case MD_NEG:
	a = SHScalar(interp, sig, p, sh, nd->a, &ta, depth + 1);
	if (a < 0 || ta != 1) {
	    return -1;
	}
	return (nd->op == SH_POS) ? a : SLNodeGet(p, MD_NEG, 0, a, -1, 0.0);
    case MD_ADD: case MD_SUB: case MD_MUL: case MD_DIV: case MD_POW:
	a = SHScalar(interp, sig, p, sh, nd->a, &ta, depth + 1);
	b = (a < 0) ? -1 : SHScalar(interp, sig, p, sh, nd->b, &tb,
		depth + 1);
	if (b < 0 || (ta == 0 && tb == 0)) {
	    return -1;
	}
	return SLNodeGet(p, nd->op, 0, a, b, 0.0);
    case MD_F1:
	a = SHScalar(interp, sig, p, sh, nd->a, &ta, depth + 1);
	if (a < 0 || ta != 1) {
	    return -1;
	}
	return SLNodeGet(p, MD_F1, nd->fn, a, -1, 0.0);
    case MD_F2:
	a = SHScalar(interp, sig, p, sh, nd->a, &ta, depth + 1);
	b = (a < 0) ? -1 : SHScalar(interp, sig, p, sh, nd->b, &tb,
		depth + 1);
	if (b < 0 || ta != 1 || tb != 1) {
	    return -1;
	}
	return SLNodeGet(p, MD_F2, nd->fn, a, b, 0.0);
    default:
	return -1;
    }
}

/* une valeur entière : $x, $x(chemin), [f ...], un flottant écrit */
static int
SHWhole(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int x, SLVal *v)
{
    SHNode *nd = &sh->node[x];

    switch (nd->op) {
    case SH_REF: {
	Tcl_Size nl, pl = 0;
	const char *nm = Tcl_GetStringFromObj(nd->name, &nl);
	const char *ps = nd->path ? Tcl_GetStringFromObj(nd->path, &pl)
		: NULL;

	return SLValRef(interp, sig, p, nm, nl, ps, pl, v);
    }
    case MD_CONST:
	SLValSet(v, NULL, 0, 1);
	v->nodes[v->n++] = SLNodeGet(p, MD_CONST, 0, -1, -1, nd->k);
	return 1;
    case SH_CALL: {
	SLVal args[16];
	int k, ok = 0;

	if (nd->n > 16) {
	    return 0;
	}
	memset(args, 0, sizeof(args));
	for (k = 0; k < nd->n; k++) {
	    if (!SHWhole(interp, sig, p, sh, sh->kid[nd->a + k], &args[k])) {
		goto done;
	    }
	}
	ok = SLCallCore(interp, p, nd->name, nd->n, args, v);
      done:
	for (k = 0; k < 16; k++) {
	    if (args[k].nodes != NULL) {
		Tcl_Free(args[k].nodes);
	    }
	}
	return ok;
    }
    default: {
	/* v18m : un calcul flottant (un argument [( E )]) : sa valeur */
	int typ, r = SHScalar(interp, sig, p, sh, x, &typ, 0);

	if (r < 0 || typ != 1) {
	    return 0;
	}
	SLValSet(v, NULL, 0, 1);
	v->nodes[v->n++] = r;
	return 1;
    }
    }
}

/* le motif pat (un nom de motif ou un tuple de motifs) reçoit v */
static int
SHLetBind(TclTypedSig *sig, SLProg *p, SLShape *sh, int pat, const SLVal *v,
	int typed, const char **names, int *lens, SLVal **vals, int *n,
	int depth)
{
    SHNode *nd = &sh->node[pat];

    if (depth > 8) {
	return 0;
    }
    if (nd->op == SH_TUPLE) {
	int m = nd->n, k, off = 0;

	if (v->t == NULL || v->t->kind == TCLT_DOUBLE || SLCount(v->t) != m) {
	    return 0;
	}
	for (k = 0; k < m; k++) {
	    TclType *ct = SLChild(v->t, k);
	    int c = SLFlatSize(ct, 0);
	    SLVal sub;

	    sub.t = ct;
	    sub.typed = 0;
	    sub.n = c;
	    sub.nodes = v->nodes + off;
	    if (c <= 0 || off + c > v->n || !SHLetBind(sig, p, sh,
		    sh->kid[nd->a + k], &sub, 0, names, lens, vals, n,
		    depth + 1)) {
		return 0;
	    }
	    off += c;
	}
	return 1;
    } else {
	Tcl_Size len;
	const char *ls = Tcl_GetStringFromObj(nd->name, &len);
	SLVal *c;
	int i;

	if (nd->op != SH_PNAME
		|| !SLLetName(sig, p, ls, ls + len, names, lens, *n)) {
	    return 0;
	}
	c = (SLVal *) Tcl_Alloc(sizeof(SLVal));
	c->t = v->t;
	c->typed = typed;
	c->n = v->n;
	c->nodes = (int *) Tcl_Alloc((v->n > 0 ? v->n : 1) * sizeof(int));
	for (i = 0; i < v->n; i++) {
	    c->nodes[i] = v->nodes[i];
	}
	names[*n] = ls;
	lens[*n] = (int) len;
	vals[(*n)++] = c;
	return 1;
    }
}

/*
 * v18m : une affectation de confort, MOTIF = VALEUR : un nom = une
 * expression flottante, un tuple de noms = un tuple de valeurs de la même
 * forme ((p,q) = ($a*$d, $b*$c)), ou un motif = une structure entière ($r,
 * $P(chemin), [f ...] développé : (A,B,C) = [cross $u $v]). Ce n'est qu'un
 * renommage : chaque nom désigne des nœuds, sans variable à l'exécution.
 * Les valeurs sont toutes prises avant que les noms le soient ((a,b) =
 * ($b,$a) échange). Un nom peut être réaffecté (il désigne alors la
 * nouvelle valeur) ; pas un paramètre ni un nom d'une affectation MOTIF =
 * $param. 0 si ce n'en est pas une.
 */
static int
SHLetCollect(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int pat, int val, const char **names, int *lens, SLVal **vals,
	int *n, int depth)
{
    SHNode *pn = &sh->node[pat], *vn = &sh->node[val];
    SLVal v;
    int ok, typ;

    if (depth > 8) {
	return 0;
    }
    if (pn->op == SH_TUPLE && vn->op == SH_TUPLE && pn->n == vn->n) {
	int k;

	for (k = 0; k < pn->n; k++) {
	    if (!SHLetCollect(interp, sig, p, sh, sh->kid[pn->a + k],
		    sh->kid[vn->a + k], names, lens, vals, n, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    }
    memset(&v, 0, sizeof(v));
    if (vn->op == SH_REF || vn->op == SH_CALL) {
	/* une valeur entière : nom, $P(chemin), appel développé */
	if (SHWhole(interp, sig, p, sh, val, &v)) {
	    ok = SHLetBind(sig, p, sh, pat, &v, v.typed, names, lens, vals,
		    n, depth);
	    Tcl_Free(v.nodes);
	    return ok;
	}
	if (v.nodes != NULL) {
	    Tcl_Free(v.nodes);
	    memset(&v, 0, sizeof(v));
	}
    }
    if (pn->op != SH_PNAME) {
	return 0;
    }
    /* un nom = une expression flottante */
    SLValSet(&v, NULL, 0, 1);
    v.nodes[0] = SHScalar(interp, sig, p, sh, val, &typ, 0);
    if (v.nodes[0] < 0 || typ != 1) {
	Tcl_Free(v.nodes);
	return 0;
    }
    v.n = 1;
    ok = SHLetBind(sig, p, sh, pat, &v, 0, names, lens, vals, n, depth);
    Tcl_Free(v.nodes);
    return ok;
}

static int
SHLet(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int pat, int val)
{
    const char *names[64];
    int lens[64], n = 0, k, j, ok;
    SLVal *vals[64];

    ok = SHLetCollect(interp, sig, p, sh, pat, val, names, lens, vals, &n,
	    0);
    for (k = 0; k < n; k++) {
	if (!ok) {
	    SLValFree(vals[k]);
	    continue;
	}
	for (j = 0; j < p->nlet; j++) {
	    if ((int) strlen(p->letName[j]) == lens[k]
		    && memcmp(p->letName[j], names[k], (size_t) lens[k]) == 0) {
		break;
	    }
	}
	if (j == p->nlet) {
	    if (p->nlet == 64) {
		SLValFree(vals[k]);
		ok = 0;
		continue;
	    }
	    p->letName[j] = (char *) Tcl_Alloc((size_t) lens[k] + 1);
	    memcpy(p->letName[j], names[k], (size_t) lens[k]);
	    p->letName[j][lens[k]] = '\0';
	    p->letVal[j] = NULL;
	    p->nlet++;
	}
	SLValFree(p->letVal[j]);
	p->letVal[j] = vals[k];
    }
    return ok;
}

/* MOTIF = $param : chaque nom du motif désigne sa case (ou sa
 * sous-structure, (r0, r1, r2) = $m) du paramètre, sans la lire */
static int
SHPatternAlias(TclTypedSig *sig, SLProg *p, SLShape *sh, int pat, TclType *t,
	Tcl_Size arg, Tcl_DString *path, int depth)
{
    SHNode *nd = &sh->node[pat];
    int k;

    if (depth > 8) {
	return 0;
    }
    if (nd->op == SH_PNAME) {
	Tcl_Size len;
	const char *s = Tcl_GetStringFromObj(nd->name, &len);

	if (p->nal == 64 || Tcl_DStringLength(path) == 0
		|| (t->kind != TCLT_DOUBLE && SLFlatSize(t, 0) <= 0)
		|| SLArgOf(sig, s, len) >= 0) {
	    return 0;
	}
	for (k = 0; k < p->nal; k++) {
	    if ((Tcl_Size) strlen(p->alName[k]) == len
		    && memcmp(p->alName[k], s, (size_t) len) == 0) {
		return 0;
	    }
	}
	p->alName[p->nal] = (char *) Tcl_Alloc((size_t) len + 1);
	memcpy(p->alName[p->nal], s, (size_t) len);
	p->alName[p->nal][len] = '\0';
	p->alPath[p->nal] = (char *) Tcl_Alloc((size_t)
		Tcl_DStringLength(path) + 1);
	strcpy(p->alPath[p->nal], Tcl_DStringValue(path));
	p->alT[p->nal] = t;
	p->alArg[p->nal++] = arg;
	return 1;
    }
    if (nd->op != SH_TUPLE || t->kind == TCLT_DOUBLE
	    || !((t->kind == TCLT_LIST && t->arity > 0)
	    || (t->kind == TCLT_PRODUCT && t->nfields > 0))
	    || nd->n != SLCount(t)) {
	return 0;
    }
    for (k = 0; k < nd->n; k++) {
	Tcl_Size old = Tcl_DStringLength(path);
	TclType *ct = SLChild(t, k);
	char buf[32];
	int ok;

	if (ct == NULL) {
	    return 0;
	}
	if (old > 0) {
	    Tcl_DStringAppend(path, ".", 1);
	}
	if (t->kind == TCLT_LIST) {
	    snprintf(buf, sizeof(buf), "%d", k);
	    Tcl_DStringAppend(path, buf, -1);
	} else {
	    Tcl_DStringAppend(path, Tcl_GetString(t->fields[k].name), -1);
	}
	ok = SHPatternAlias(sig, p, sh, sh->kid[nd->a + k], ct, arg, path,
		depth + 1);
	Tcl_DStringSetLength(path, old);
	if (!ok) {
	    return 0;
	}
    }
    return 1;
}

static int
SHAssign(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int pat, int val)
{
    SHNode *vn = &sh->node[val];
    Tcl_Size arg, nl;
    const char *nm;
    TclType *tp;
    Tcl_DString path;
    int ok;

    if (vn->op != SH_REF || vn->path != NULL) {
	return 0;
    }
    nm = Tcl_GetStringFromObj(vn->name, &nl);
    if ((arg = SLArgOf(sig, nm, nl)) < 0) {
	return 0;
    }
    tp = TclAnnotTypeOf(interp, sig->a[arg].typeText);
    if (tp == NULL) {
	Tcl_ResetResult(interp);
	return 0;
    }
    Tcl_DStringInit(&path);
    ok = SHPatternAlias(sig, p, sh, pat, tp, arg, &path, 0);
    Tcl_DStringFree(&path);
    return ok;
}

/* la partie x du tuple rendu, de type t : un tuple de la forme de t, une
 * structure entière de même forme, ou une feuille (un flottant) */
static int
SHMatch(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int x, TclType *t, int depth)
{
    SHNode *nd = &sh->node[x];
    Tcl_Size n, k;

    if (depth > 8) {
	return 0;
    }
    if (t->kind == TCLT_DOUBLE) {
	int typ, r = SHScalar(interp, sig, p, sh, x, &typ, 0);

	if (r < 0 || typ != 1) {
	    if (p->whyLeaf == NULL) {
		p->whyLeaf = SHNodeText(interp, nd);
		Tcl_IncrRefCount(p->whyLeaf);
	    }
	    return 0;
	}
	SLShapePush(p, p->nleaf);
	return SLLeafAddNode(p, r);
    }
    if (t->kind == TCLT_LIST && t->arity > 0) {
	n = t->arity;
    } else if (t->kind == TCLT_PRODUCT && t->nfields > 0) {
	n = t->nfields;
    } else {
	return 0;
    }
    if (nd->op == SH_REF || nd->op == SH_CALL) {
	/* une structure entière à cette place : un nom, $P(chemin), un
	 * appel développé, de la même forme (le retour typé convertit une
	 * liste en produit de même forme, et inversement) */
	SLVal v;
	int i = 0, ok;

	memset(&v, 0, sizeof(v));
	ok = SHWhole(interp, sig, p, sh, x, &v) && v.t != NULL
		&& v.t->kind != TCLT_DOUBLE && SLSameShape(v.t, t, 0)
		&& SLPushVal(p, t, &v, &i);
	if (v.nodes != NULL) {
	    Tcl_Free(v.nodes);
	}
	if (!ok && p->whyLeaf == NULL) {
	    p->whyLeaf = SHNodeText(interp, nd);
	    Tcl_IncrRefCount(p->whyLeaf);
	}
	return ok;
    }
    if (nd->op != SH_TUPLE) {
	return 0;
    }
    if (nd->n == 1 && n != 1) {
	return SHMatch(interp, sig, p, sh, sh->kid[nd->a], t, depth + 1);
    }
    if (nd->n != n) {
	return 0;
    }
    SLShapePush(p, (int) -n);
    for (k = 0; k < n; k++) {
	TclType *ct = SLChild(t, (int) k);

	if (ct == NULL || !SHMatch(interp, sig, p, sh,
		sh->kid[nd->a + k], ct, depth + 1)) {
	    return 0;
	}
    }
    return 1;
}

/* v18n : given, un graphe de forme déjà fait (le corps d'un lmap), sinon
 * celui du bytecode du corps */
static SLProg *
SLCompileEx(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *bodyPtr,
	size_t gen, Tcl_Namespace *ns, int depth, SLShape *given)
{
    SLProg *p = (SLProg *) Tcl_Alloc(sizeof(SLProg));
    Tcl_Size len, per = 0;
    const char *s, *e;
    TclType *rt;

    memset(p, 0, sizeof(SLProg));
    p->body = bodyPtr;
    Tcl_IncrRefCount(bodyPtr);
    p->gen = gen;
    p->cns = ns;
    p->cdepth = depth;
    s = Tcl_GetStringFromObj(bodyPtr, &len);
    e = s + len;
    SLTrim(&s, &e);
    rt = (sig->retText != NULL && sig->unfold == 0 && !sig->rest
	    && sig->nopts == 0) ? TclAnnotTypeOf(interp, sig->retText) : NULL;
    if (rt == NULL) {
	Tcl_ResetResult(interp);
	p->why = "no plain typed return (or options, args, {*}T)";
	return p;
    }
    /* v18m : en cases (une liste de longueur fixe en cases de
     * flottants), sinon toute collection typée de forme fixe (listes de
     * longueur fixe, produits) faite de flottants : le résultat en listes,
     * puis le retour typé ordinaire */
    p->cells = (rt->kind == TCLT_LIST && rt->arity > 0 && rt->elem != NULL
	    && (rt->compactWanted || rt->elem->compactWanted)
	    && (per = TclCompactFloatLeaves(rt->elem)) > 0);
    if (!p->cells && !((rt->kind == TCLT_LIST && rt->arity > 0)
	    || (rt->kind == TCLT_PRODUCT && rt->nfields > 0)
	    || (rt->kind == TCLT_DOUBLE && !rt->nominal
		&& SLAllPlain(rt, 0)))) {
	/* (v18m : un double simple aussi, {double}dot) */
	p->why = "the return type is neither a plain double nor a "
		"fixed-shape collection of floats";
	return p;
    }
    if (s == e || *s != '(') {
	p->why = "the body is not one parenthesized expression";
	return p;
    }
    {
	/* v18m : le graphe de forme de l'analyseur d'expr, lié aux types */
	SLShape *sh;
	int k;

	if (given != NULL) {
	    sh = given;
	    sh->refCount++;
	} else {
	    sh = SHOf(interp, bodyPtr);
	}

	if (!sh->ok) {
	    p->why = sh->why;
	    if (sh->whyPart != NULL) {
		p->whyLeaf = sh->whyPart;
		Tcl_IncrRefCount(p->whyLeaf);
	    }
	    SHRelease(sh);
	    return p;
	}
	for (k = 0; k < sh->nstmt; k++) {
	    if (!SHAssign(interp, sig, p, sh, sh->stmtPat[k], sh->stmtVal[k])
		    && !SHLet(interp, sig, p, sh, sh->stmtPat[k],
			sh->stmtVal[k])) {
		p->why = SH_WHY_STMT;
		DecrIf(p->whyLeaf);
		p->whyLeaf = SHTreeText(interp, sh->stmtText[k], 0);
		Tcl_IncrRefCount(p->whyLeaf);
		SHRelease(sh);
		return p;
	    }
	}
	if (!SHMatch(interp, sig, p, sh, sh->result, rt, 0)
		|| (p->cells && p->nleaf != rt->arity * per)) {
	    p->why = (p->whyLeaf != NULL) ? SH_WHY_PART
		    : "the tuples do not have the shape of the return type";
	    SHRelease(sh);
	    return p;
	}
	SHRelease(sh);
	p->retTp = rt;
	p->nelem = (rt->kind == TCLT_LIST) ? rt->arity : 1;
	p->ok = 1;
	return p;
    }
}



static SLProg *
SLCompile(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *bodyPtr,
	size_t gen, Tcl_Namespace *ns, int depth)
{
    return SLCompileEx(interp, sig, bodyPtr, gen, ns, depth, NULL);
}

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
static void
CELiteral(Tcl_Obj *out, const char *v, Tcl_Size len)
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
	Tcl_AppendToObj(out, "{", 1);
	Tcl_AppendToObj(out, v, len);
	Tcl_AppendToObj(out, "}", 1);
	return;
    }
    Tcl_AppendToObj(out, "\"", 1);
    for (k = 0; k < len; k++) {
	char c = v[k];

	switch (c) {
	case '\\': case '"': case '$': case '[': case ']':
	    Tcl_AppendPrintfToObj(out, "\\%c", c);
	    break;
	case '\n': Tcl_AppendToObj(out, "\\n", 2); break;
	case '\t': Tcl_AppendToObj(out, "\\t", 2); break;
	case '\r': Tcl_AppendToObj(out, "\\r", 2); break;
	default:
	    if ((unsigned char) c < 0x20) {
		Tcl_AppendPrintfToObj(out, "\\x%02x", (unsigned char) c);
	    } else {
		Tcl_AppendToObj(out, &c, 1);
	    }
	}
    }
    Tcl_AppendToObj(out, "\"", 1);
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

/* une feuille : son texte canonique même (une liste d'un élément) */
static Tcl_Obj *
CELeaf(Tcl_Obj *text)
{
    return text;
}

static Tcl_Obj *
CENode(Tcl_Obj *l, const char *op, Tcl_Size oplen, Tcl_Obj *r)
{
    Tcl_Obj *e[3];

    e[0] = l;
    e[1] = Tcl_NewStringObj(op, oplen);
    e[2] = r;
    return Tcl_NewListObj(3, e);
}

static Tcl_Obj *CEParseTok(Tcl_Interp *interp, Tcl_Token *t, int bare,
	int depth);
static int CEFormatArgs(Tcl_Interp *interp, Tcl_Obj *t, Tcl_Obj *out,
	int bare, int depth);

/* la chaîne de « , » de n opérandes ({} s'il n'y en a pas) */
static Tcl_Obj *
CEChain(Tcl_Interp *interp, Tcl_Token **ops, int n, int bare, int depth)
{
    Tcl_Obj *acc;
    int k;

    if (n == 0) {
	return Tcl_NewObj();
    }
    if ((acc = CEParseTok(interp, ops[0], bare, depth + 1)) == NULL) {
	return NULL;
    }
    for (k = 1; k < n; k++) {
	Tcl_Obj *r = CEParseTok(interp, ops[k], bare, depth + 1);

	if (r == NULL) {
	    Tcl_DecrRefCount(Tcl_NewListObj(1, &acc));
	    return NULL;
	}
	acc = CENode(acc, ",", 1, r);
    }
    return acc;
}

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

/* l'arbre du jeton SUB_EXPR t (bare : un nom nu permis ici, la gauche de
 * « = » ou la droite de « is ») */
static Tcl_Obj *
CEParseTok(Tcl_Interp *interp, Tcl_Token *t, int bare, int depth)
{
    Tcl_Token *c = t + 1, *end = t + 1 + t->numComponents, *ops[256];
    Tcl_Obj *out;
    int n;

    if (depth > 200) {
	return CEError(interp, "expression too deep", t->start, t->size);
    }
    if (t->type != TCL_TOKEN_SUB_EXPR || t->numComponents < 1) {
	return CEError(interp, "unexpected token", t->start, t->size);
    }
    if (c->type != TCL_TOKEN_OPERATOR) {
	/* une feuille */
	out = Tcl_NewObj();
	if (t->start[0] == '{' && t->numComponents == 1
		&& c->type == TCL_TOKEN_TEXT) {
	    CELiteral(out, c->start, c->size);
	} else if (t->start[0] == '"' && t->numComponents == 1
		&& c->type == TCL_TOKEN_TEXT) {
	    CELiteral(out, c->start, c->size);
	} else if (t->start[0] == '"') {
	    /* une chaîne avec des substitutions : telle qu'écrite */
	    Tcl_AppendToObj(out, t->start, t->size);
	} else if (c->type == TCL_TOKEN_TEXT && t->numComponents == 1) {
	    Tcl_Obj *num = CENumber(c->start, c->size);

	    if (num != NULL) {
		Tcl_DecrRefCount(out);
		out = num;
	    } else if (bare && CEIsName(c->start, c->size, 1)) {
		Tcl_AppendToObj(out, c->start, c->size);
	    } else {
		CELiteral(out, c->start, c->size);	/* true, un mot */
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
		Tcl_AppendToObj(out, "${", 2);
		Tcl_AppendToObj(out, c[1].start, c[1].size);
		if (c->numComponents == 2) {
		    Tcl_AppendPrintfToObj(out, "(%.*s)", (int) c[2].size,
			    c[2].start);
		}
		Tcl_AppendToObj(out, "}", 1);
	    } else {
		/* un indice calculé : la variable entre guillemets, telle
		 * qu'écrite (la même lecture) */
		Tcl_AppendToObj(out, "\"", 1);
		for (k2 = 0; k2 < t->size; k2++) {
		    if (t->start[k2] == '"') {
			Tcl_AppendToObj(out, "\\", 1);
		    }
		    Tcl_AppendToObj(out, t->start + k2, 1);
		}
		Tcl_AppendToObj(out, "\"", 1);
	    }
	} else if ((c->type == TCL_TOKEN_COMMAND
		|| (c->type == TCL_TOKEN_SUB_EXPR && c->numComponents == 0))
		&& t->numComponents == 1) {
	    /* [cmd], [( E )] : "[cmd]" */
	    Tcl_AppendToObj(out, "\"", 1);
	    Tcl_AppendToObj(out, c->start, c->size);
	    Tcl_AppendToObj(out, "\"", 1);
	} else {
	    Tcl_DecrRefCount(out);
	    return CEError(interp, "cannot write this operand canonically",
		    t->start, t->size);
	}
	return CELeaf(out);
    }
    n = SHOperands(c, end, ops, 256);
    if (n < 0) {
	return CEError(interp, "unexpected tokens", t->start, t->size);
    }
    if (c->size == 1 && c->start[0] == '(') {
	/* (un motif d'affectation : ses noms nus) */
	Tcl_Obj *el = CEChain(interp, ops, n, bare, depth);

	return (el == NULL) ? NULL : CENode(Tcl_NewObj(), "()", 2, el);
    }
    if (c->size == 1 && c->start[0] == '?' && n == 3) {
	Tcl_Obj *cc, *a, *b;

	if ((cc = CEParseTok(interp, ops[0], 0, depth + 1)) == NULL) {
	    return NULL;
	}
	Tcl_IncrRefCount(cc);
	a = CEParseTok(interp, ops[1], 0, depth + 1);
	b = (a == NULL) ? NULL : CEParseTok(interp, ops[2], 0, depth + 1);
	if (b == NULL) {
	    if (a != NULL) {
		Tcl_DecrRefCount(Tcl_NewListObj(1, &a));
	    }
	    Tcl_DecrRefCount(cc);
	    return NULL;
	}
	out = CENode(cc, "?", 1, CENode(a, ":", 1, b));
	Tcl_DecrRefCount(cc);
	return out;
    }
    if (n == 2 && CEIsBinOp(c->start, c->size)) {
	Tcl_Obj *l, *r;
	int isAssign = (c->size == 1 && c->start[0] == '=');
	int isIs = (c->size == 2 && memcmp(c->start, "is", 2) == 0);

	if ((l = CEParseTok(interp, ops[0], isAssign || isIs, depth + 1))
		== NULL) {
	    return NULL;
	}
	Tcl_IncrRefCount(l);
	r = CEParseTok(interp, ops[1], isIs, depth + 1);
	if (r == NULL) {
	    Tcl_DecrRefCount(l);
	    return NULL;
	}
	out = CENode(l, c->start, c->size, r);
	Tcl_DecrRefCount(l);
	return out;
    }
    if (n == 1 && c->size == 1 && strchr("-+!~", c->start[0]) != NULL) {
	Tcl_Obj *x = CEParseTok(interp, ops[0], 0, depth + 1);

	return (x == NULL) ? NULL : CENode(Tcl_NewObj(), c->start, 1, x);
    }
    if (CEIsName(c->start, c->size, 0)) {
	/* une fonction (le nom de l'opérateur), ses arguments */
	Tcl_Obj *args = CEChain(interp, ops, n, 0, depth);

	return (args == NULL) ? NULL
		: CENode(Tcl_NewObj(), c->start, c->size, args);
    }
    return CEError(interp, "cannot write this operator canonically",
	    t->start, t->size);
}

static int
ExprParseObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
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
    r = CEParseTok(interp, parse.tokenPtr, 0, 0);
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

static int
CEFormat(Tcl_Interp *interp, Tcl_Obj *t, Tcl_Obj *out, int bare, int depth)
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
	    if (CEFormat(interp, ev[2], out, 0, depth + 1) != TCL_OK) {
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
	if (CEFormat(interp, ev[0], out, 0, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, " ? ", 3);
	if (CEFormat(interp, bv[0], out, 0, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, " : ", 3);
	if (CEFormat(interp, bv[2], out, 0, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendToObj(out, ")", 1);
	return TCL_OK;
    } else if (CEIsBinOp(op, ol) && strcmp(op, ",") != 0
	    && strcmp(op, ":") != 0) {
	Tcl_AppendToObj(out, "(", 1);
	if (CEFormat(interp, ev[0], out, strcmp(op, "=") == 0
		|| strcmp(op, "is") == 0, depth + 1) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_AppendPrintfToObj(out, " %s ", op);
	if (CEFormat(interp, ev[2], out, strcmp(op, "is") == 0, depth + 1)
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
	return CEFormat(interp, ev[2], out, bare, depth + 1);
    }
    return CEFormat(interp, t, out, bare, depth + 1);
}

/* ::tcl::expr::literal VALEUR : la feuille d'une valeur, protégée
 * ({valeur}, ou "…" échappé) : jamais relue comme du code */
static int
ExprLiteralObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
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

static int
ExprFormatObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *out;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "tree");
	return TCL_ERROR;
    }
    out = Tcl_NewObj();
    Tcl_IncrRefCount(out);
    if (CEFormat(interp, objv[1], out, 0, 0) != TCL_OK) {
	Tcl_DecrRefCount(out);
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, out);
    Tcl_DecrRefCount(out);
    return TCL_OK;
}

/*
 * v18m : straight -graph PROC : le graphe exécuté, lisible par un script :
 * inputs (les entrées : champ, ou champ(chemin)), nodes (dans l'ordre de
 * calcul : {in K}, {const X}, {neg A}, {+ A B} - * / **, {sqrt A},
 * {hypot A B}...), leaves (les nœuds du tuple rendu, dans l'ordre), inlined
 * (les procédures développées).
 */
static Tcl_Obj *
SLGraphObj(TclTypedSig *sig, const SLProg *p)
{
    Tcl_Obj *r = Tcl_NewListObj(0, NULL), *l;
    int k, f;

    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < p->nin; k++) {
	const SLInput *ip = &p->in[k];
	Tcl_Obj *nm = Tcl_DuplicateObj(sig->a[ip->arg].local);

	if (ip->path != NULL) {
	    Tcl_AppendPrintfToObj(nm, "(%s)", ip->path);
	}
	Tcl_ListObjAppendElement(NULL, l, nm);
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("inputs", -1));
    Tcl_ListObjAppendElement(NULL, r, l);
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < p->nnode; k++) {
	const SLNode *n = &p->node[k];
	Tcl_Obj *e = Tcl_NewListObj(0, NULL);
	const char *op = "?";

	switch (n->op) {
	case MD_VAR: op = "in"; break;
	case MD_CONST: op = "const"; break;
	case MD_NEG: op = "neg"; break;
	case MD_ADD: op = "+"; break;
	case MD_SUB: op = "-"; break;
	case MD_MUL: op = "*"; break;
	case MD_DIV: op = "/"; break;
	case MD_POW: op = "**"; break;
	case MD_F1: case MD_F2:
	    for (f = 0; mapFuncs[f].name; f++) {
		if (mapFuncs[f].fn == n->fn) {
		    op = mapFuncs[f].name;
		    break;
		}
	    }
	    break;
	}
	Tcl_ListObjAppendElement(NULL, e, Tcl_NewStringObj(op, -1));
	if (n->op == MD_CONST) {
	    Tcl_ListObjAppendElement(NULL, e, Tcl_NewDoubleObj(n->k));
	} else {
	    Tcl_ListObjAppendElement(NULL, e, Tcl_NewIntObj(n->a));
	    if (n->b >= 0) {
		Tcl_ListObjAppendElement(NULL, e, Tcl_NewIntObj(n->b));
	    }
	}
	Tcl_ListObjAppendElement(NULL, l, e);
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("nodes", -1));
    Tcl_ListObjAppendElement(NULL, r, l);
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < p->nleaf; k++) {
	Tcl_ListObjAppendElement(NULL, l, Tcl_NewIntObj(p->leaf[k].root));
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("leaves", -1));
    Tcl_ListObjAppendElement(NULL, r, l);
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].cmd != NULL) {
	    Tcl_ListObjAppendElement(NULL, l, p->dep[k].name);
	}
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("inlined", -1));
    Tcl_ListObjAppendElement(NULL, r, l);
    return r;
}

/* ::tcl::unsupported::straight PROC : la procédure s'exécute-t-elle en
 * ligne droite ? {1 inputs N parts M} ou {0 why TEXTE ?part TEXTE?} */
static int
StraightObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Proc *procPtr;
    TclTypedSig *sig;
    SLProg *p;
    size_t uid, gen = 0;
    Tcl_Obj *r;
    int graph = 0;

    if (objc == 3 && strcmp(Tcl_GetString(objv[1]), "-graph") == 0) {
	graph = 1;
	objv++;
	objc--;
    }
    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "?-graph? procName");
	return TCL_ERROR;
    }
    procPtr = TclFindProc((Interp *) interp, Tcl_GetString(objv[1]));
    if (procPtr == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("\"%s\" isn't a procedure",
		Tcl_GetString(objv[1])));
	return TCL_ERROR;
    }
    sig = (TclTypedSig *) procPtr->typedSig;
    r = Tcl_NewListObj(0, NULL);
    if (sig == NULL) {
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(0));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("why", 3));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		"not a typed procedure", -1));
	Tcl_SetObjResult(interp, r);
	return TCL_OK;
    }
    (void) TclTypesGeneration(interp, &uid, &gen);
    SLProcCompiled(interp, procPtr, Tcl_GetString(objv[1]));
    p = SLGet(interp, sig, procPtr->bodyPtr,
	    (Tcl_Namespace *) procPtr->cmdPtr->nsPtr, gen, 0);
    if (p == NULL) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj("0 why busy", -1));
	return TCL_OK;
    }
    if (graph && p->ok) {
	Tcl_SetObjResult(interp, SLGraphObj(sig, p));
	return TCL_OK;
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(p->ok));
    if (p->ok) {
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("inputs", 6));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(p->nin));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("parts", 5));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(p->nleaf));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("ops", 3));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(p->nops));
	if (p->ndep > 0) {
	    int k, nc = 0;

	    for (k = 0; k < p->ndep; k++) {
		nc += (p->dep[k].cmd != NULL);
	    }
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("inlined", 7));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(nc));
	}
    } else {
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("why", 3));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		p->why != NULL ? p->why : "?", -1));
	if (p->whyLeaf != NULL) {
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("part", 4));
	    Tcl_ListObjAppendElement(NULL, r, p->whyLeaf);
	}
    }
    Tcl_SetObjResult(interp, r);
    return TCL_OK;
}


/* v18m : le nombre au chemin en rangs de ip dans le contenu v (une
 * collection typée en objets ; un niveau en cases de scalaires lu dans sa
 * case) ; 0 si ce n'est pas un double à cet endroit */
static int
SLReadObj(Tcl_Obj *v, const SLInput *ip, double *out)
{
    Tcl_Obj *cur = v, **ev;
    Tcl_Size n;
    int k;
    MNum m;

    for (k = 0; k < ip->npix; k++) {
	const unsigned char *cd;
	Tcl_Size cl;
	size_t cs;
	int ck, cz;

	cur = TCL_ANNOT_CONTENT(cur);
	if (k == ip->npix - 1
		&& TclCompactScalarInfo(cur, &cl, &cd, &cs, &ck, &cz)) {
	    if (ip->pix[k] >= cl
		    || !VecCellNum(cd + (size_t) ip->pix[k] * cs, ck, cz, &m)
		    || m.isD != 1) {
		return 0;
	    }
	    *out = m.d;
	    return 1;
	}
	if (!TclHasInternalRep(cur, &tclListType)
		|| Tcl_ListObjGetElements(NULL, cur, &n, &ev) != TCL_OK
		|| ip->pix[k] >= n) {
	    return 0;
	}
	cur = ev[ip->pix[k]];
    }
    if (!MNumOf(TCL_ANNOT_CONTENT(cur), &m) || m.isD != 1) {
	return 0;
    }
    *out = m.d;
    return 1;
}

static int SLRun(Tcl_Interp *interp, void *sigv, Tcl_Obj *bodyPtr,
	Tcl_Obj *const words[], Tcl_Size nwords, int *triedPtr);
static int SLReadObj(Tcl_Obj *v, const SLInput *ip, double *out);
static int SLFlatProduct(const SLProg *p, const TclTypedSig *sig);

/* v18m : l'entrée ip, lue dans la valeur o de son champ ; 0 si elle n'y
 * est pas (le corps s'exécute) */
static int
SLReadInput(const SLInput *ip, Tcl_Obj *o, double *x)
{
    if (ip->cell) {
	const unsigned char *data;
	Tcl_Size n;
	size_t stride;
	Tcl_Obj *v;
	TclType *vt;

	if (!TclIsAnnotated(o) || !TclAnnotIsSettled(o)
		|| TclAnnotInfo(o, &v, &vt, NULL, NULL) != 1) {
	    return 0;
	}
	if (ip->lay == NULL
		|| !TclCompactCellsOf(v, ip->lay, &data, &n, &stride)) {
	    /* v18m : une collection typée en objets : le chemin en rangs,
	     * niveau par niveau (une ligne en cases lue dans sa case) */
	    return SLReadObj(v, ip, x);
	}
	if (ip->idx >= n) {
	    return 0;
	}
	data += (size_t) ip->idx * stride + ip->off;
	if (ip->size == 4) {
	    float f;

	    memcpy(&f, data, 4);
	    *x = (double) f;
	} else {
	    memcpy(x, data, 8);
	}
	return 1;
    } else {
	MNum m;

	if (!MNumOf(TCL_ANNOT_CONTENT(o), &m) || m.isD != 1) {
	    return 0;
	}
	*x = m.d;
	return 1;
    }
}

/* v18m : la valeur rendue, faite des feuilles out (une référence propre),
 * ou NULL (le corps s'exécute) */
static Tcl_Obj *
SLResultObj(Tcl_Interp *interp, TclTypedSig *sig, const SLProg *p,
	const double *out)
{
    Tcl_Obj *res = NULL;
    int k;

    if (p->cells) {
	res = TclCompactNewDoubles(interp, p->retTp, out, p->nelem);
    } else if (p->retTp->kind == TCLT_DOUBLE && sig->unfold == 0) {
	/* un double simple : la valeur typée, comme la liaison d'un
	 * {double} (le cas rapide de DeclareTypedTp) */
	res = TclNewAnnotatedShared(interp, p->retTp, -1,
		Tcl_NewDoubleObj(out[0]));
    } else if (SLFlatProduct(p, sig)) {
	/* un produit de flottants simples ({cplx}) : la valeur typée faite
	 * directement (ce que ScalarProductQuick ferait de la liste) */
	Tcl_Obj *ev[16];

	for (k = 0; k < p->nleaf; k++) {
	    ev[k] = Tcl_NewDoubleObj(out[k]);
	}
	res = TclNewAnnotatedOwn(Tcl_NewListObj(p->nleaf, ev),
		TclTypeRefFor(interp, p->retTp, -1));
    } else {
	/* en listes, puis le même retour typé que le corps ordinaire */
	int pos = 0;
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	Tcl_SetObjResult(interp, SLBuild(p, out, &pos));
	if (TclTypedProcReturn(interp, sig, TCL_OK) == TCL_OK) {
	    res = Tcl_GetObjResult(interp);
	    Tcl_IncrRefCount(res);
	}
	Tcl_RestoreInterpState(interp, st);
	return res;
    }
    if (res != NULL) {
	Tcl_IncrRefCount(res);
    }
    return res;
}

/*
 * v18m : le programme en ligne droite du corps, à jour : compilé si le
 * corps, la génération des types ou une procédure développée a changé.
 * NULL pendant sa propre compilation (un appel récursif).
 */
static SLProg *
SLGet(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *bodyPtr,
	Tcl_Namespace *ns, size_t gen, int depth)
{
    SLProg *p = (SLProg *) sig->slp;

    if (sig->slBusy) {
	return NULL;
    }
    if (p != NULL && p->body != bodyPtr && p->gen == gen) {
	/* (une copie de la procédure partage la signature : même texte,
	 * même programme) */
	Tcl_Size l1, l2;
	const char *t1 = Tcl_GetStringFromObj(p->body, &l1);
	const char *t2 = Tcl_GetStringFromObj(bodyPtr, &l2);

	if (l1 == l2 && memcmp(t1, t2, (size_t) l1) == 0) {
	    Tcl_IncrRefCount(bodyPtr);
	    Tcl_DecrRefCount(p->body);
	    p->body = bodyPtr;
	}
    }
    if (p != NULL && p->body == bodyPtr && p->gen == gen
	    && (p->ndep == 0 || SLDepsOk(interp, p))) {
	return p;
    }
    sig->slp = NULL;
    SLFree(p);
    sig->slBusy = 1;
    p = SLCompile(interp, sig, bodyPtr, gen, ns, depth);
    sig->slBusy = 0;
    if (sig->slp != NULL) {
	SLFree((SLProg *) sig->slp);
    }
    sig->slp = p;
    return p;
}

/* Le retour est-il un produit de champs double simples, sans dépliage ? */
static int
SLFlatProduct(const SLProg *p, const TclTypedSig *sig)
{
    const TclType *rt = p->retTp;
    Tcl_Size i;

    if (sig->unfold != 0 || rt == NULL || rt->kind != TCLT_PRODUCT
	    || rt->compactWanted || rt->binTag != NULL
	    || rt->nfields != p->nleaf || rt->nfields == 0
	    || rt->nfields > 16) {
	return 0;
    }
    for (i = 0; i < rt->nfields; i++) {
	const TclType *ft = rt->fields[i].type;

	if (ft == NULL || ft->kind != TCLT_DOUBLE || ft->binLink != NULL
		|| ft->pred != NULL) {
	    return 0;
	}
    }
    return 1;
}

int
TclTypedProcStraight(Tcl_Interp *interp, void *sigv, Tcl_Obj *bodyPtr)
{
    return SLRun(interp, sigv, bodyPtr, NULL, 0, NULL);
}

/*
 * v18m : la ligne droite AVANT la liaison des arguments, sur les mots de
 * l'appel : seulement pour un appel simple (que des champs positionnels, le
 * bon nombre de mots) dont chaque entrée est déjà du type de son champ (une
 * valeur typée réglée de ce type, ou un nombre flottant pour un {double}).
 * Aucune locale n'est déclarée. TCL_OK : le résultat est posé ;
 * TCL_CONTINUE : lier comme d'habitude (*triedPtr : le calcul a été tenté et
 * refusé, inutile de recommencer après la liaison).
 */
static Tcl_Obj *SLWordOf(Tcl_Interp *interp, TclTypedSig *sig,
	Tcl_Size arg, Tcl_Obj *const words[], Tcl_Size nwords, size_t gen);

/* v18m : la valeur o entre-t-elle telle quelle dans le champ a (ce que la
 * liaison accepterait sans rien changer) ? Une valeur typée réglée de ce
 * type même, ou un nombre flottant nu pour un {double} simple (un entier
 * passe par la liaison) */
static int
SLWordCheck(Tcl_Interp *interp, TypedArg *a, Tcl_Obj *o, size_t gen)
{
    TclType *vt = NULL;

    if (a->ctp == NULL || a->ctpGen != gen) {
	a->ctp = TclAnnotTypeOf(interp, a->typeText);
	a->ctpGen = gen;
    }
    if (a->ctp == NULL) {
	return 0;
    }
    if (TclIsAnnotated(o)) {
	/* le raccourci de DeclareTypedTp : réglée, et de ce type même */
	return TclAnnotIsSettled(o)
		&& TclAnnotInfo(o, NULL, &vt, NULL, NULL) == 1
		&& vt == a->ctp;
    }
    if (a->ctp->kind == TCLT_DOUBLE && !a->ctp->nominal
	    && a->ctp->binLink == NULL && a->ctp->pred == NULL) {
	MNum m;

	return MNumOf(o, &m) && m.isD == 1;
    }
    return 0;
}

int
TclTypedProcStraightArgs(Tcl_Interp *interp, void *sigv, Tcl_Obj *bodyPtr,
	Tcl_Size objc, Tcl_Obj *const objv[], int *triedPtr)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size j;

    *triedPtr = 0;
    if (sig == NULL || sig->n <= 0 || sig->nopts > 0 || sig->vpos >= 0
	    || sig->rest || sig->npos != sig->n || objc != sig->npos) {
	return TCL_CONTINUE;
    }
    for (j = 0; j < sig->n; j++) {
	if (sig->a[j].isVar || sig->a[j].optKind != OPT_NONE) {
	    return TCL_CONTINUE;
	}
    }
    {
	/* chaque mot du type de son champ, même ceux que le calcul ne lit
	 * pas (la liaison les vérifierait) */
	size_t uid, gen = 0;

	(void) TclTypesGeneration(interp, &uid, &gen);
	for (j = 0; j < sig->npos; j++) {
	    if (SLWordOf(interp, sig, sig->pos[j], objv, objc, gen) == NULL) {
		return TCL_CONTINUE;
	    }
	}
    }
    return SLRun(interp, sigv, bodyPtr, objv, objc, triedPtr);
}

/* Le mot d'appel de l'entrée ip, s'il est déjà du type de son champ. */
static Tcl_Obj *
SLWordOf(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size arg,
	Tcl_Obj *const words[], Tcl_Size nwords, size_t gen)
{
    TypedArg *a = &sig->a[arg];
    Tcl_Obj *o = NULL;
    TclType *vt = NULL;
    Tcl_Size j;

    for (j = 0; j < nwords; j++) {
	if (sig->pos[j] == arg) {
	    o = words[j];
	    break;
	}
    }
    if (o == NULL) {
	return NULL;
    }
    (void) vt;
    return SLWordCheck(interp, a, o, gen) ? o : NULL;
}

static int
SLRun(Tcl_Interp *interp, void *sigv, Tcl_Obj *bodyPtr,
	Tcl_Obj *const words[], Tcl_Size nwords, int *triedPtr)
{
    Interp *iPtr = (Interp *) interp;
    TclTypedSig *sig = (TclTypedSig *) sigv;
    SLProg *p;
    size_t uid, gen = 0;
    double inbuf[64], outbuf[64], valbuf[256], *in = inbuf, *out = outbuf;
    double *val = valbuf;
    int k, rc = TCL_CONTINUE;
    Tcl_Obj *res;

    if (sig == NULL || sig->retText == NULL || bodyPtr == NULL
	    || iPtr->tracePtr != NULL || iPtr->tracesForbiddingInline > 0
	    || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || VecEnv(VEC_ENV_NOSTRAIGHT)
	    || Tcl_LimitTypeEnabled(interp, TCL_LIMIT_COMMANDS)
	    || Tcl_LimitTypeEnabled(interp, TCL_LIMIT_TIME)) {
	return TCL_CONTINUE;
    }
    (void) TclTypesGeneration(interp, &uid, &gen);
    p = SLGet(interp, sig, bodyPtr,
	    (Tcl_Namespace *) iPtr->varFramePtr->nsPtr, gen, 0);
    if (p == NULL || !p->ok) {
	return TCL_CONTINUE;
    }
    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].cmd != NULL && p->dep[k].cmd->tracePtr != NULL) {
	    return TCL_CONTINUE;	/* une trace d'exécution sur f : le corps
					 * l'appellera */
	}
    }
    if (p->nin > 64) {
	in = (double *) Tcl_Alloc(p->nin * sizeof(double));
    }
    if (p->nleaf > 64) {
	out = (double *) Tcl_Alloc(p->nleaf * sizeof(double));
    }
    for (k = 0; k < p->nin; k++) {
	const SLInput *ip = &p->in[k];
	Tcl_Obj *o;

	if (words != NULL) {
	    /* (chaque mot déjà vérifié : TclTypedProcStraightArgs) */
	    Tcl_Size j = SLPosOf(sig, ip->arg);

	    if (j < 0 || j >= nwords) {
		goto done;
	    }
	    o = words[j];
	} else {
	    Var *var = FieldVar(interp, &sig->a[ip->arg]);

	    if (var == NULL || TclIsVarLink(var) || TclIsVarArray(var)
		    || !TclIsVarDirectReadable(var)
		    || (o = var->value.objPtr) == NULL) {
		goto done;
	    }
	}
	if (!SLReadInput(ip, o, &in[k])) {
	    goto done;
	}
    }
    if (triedPtr != NULL) {
	*triedPtr = 1;			/* les entrées lues : le calcul seul
					 * peut encore refuser */
    }
    if (p->nnode > 256) {
	val = (double *) Tcl_Alloc(p->nnode * sizeof(double));
    }
    if (!SLNodesRun(p, in, val)) {
	goto done;			/* non fini, division par zéro... */
    }
    for (k = 0; k < p->nleaf; k++) {
	out[k] = val[p->leaf[k].root];
    }
    if ((res = SLResultObj(interp, sig, p, out)) != NULL) {
	SetRet(interp, sig, res);
	Tcl_DecrRefCount(res);
	rc = TCL_OK;
    }
  done:
    if (in != inbuf) {
	Tcl_Free(in);
    }
    if (out != outbuf) {
	Tcl_Free(out);
    }
    if (val != valbuf) {
	Tcl_Free(val);
    }
    return rc;
}

/*
 * v18m : la vectorisation d'une procédure en ligne droite sur une
 * collection : lmap x $L {f ARG ...}, f une procédure typée en ligne droite
 * (avec ce qu'elle développe), x un de ses arguments, les autres des
 * variables (lues une fois : le corps est pur) ou des nombres. Le graphe de
 * f est calculé par blocs de VPC_LANES éléments, nœud par nœud sur tout le
 * bloc ; chaque résultat est fait comme f le rendrait. Le sens de la boucle
 * est gardé : chaque élément doit entrer tel quel dans son champ (comme la
 * ligne droite avant la liaison), et au moindre écart (un élément d'un autre
 * type, un calcul refusé, une trace) rien n'est fait, la boucle ordinaire
 * s'exécute. À la fin, x vaut le dernier élément, comme après la boucle.
 */

#define VPC_LANES 32
#define VPC_MIN 4

typedef struct VecPCall {
    Tcl_Obj *name;		/* la commande */
    int nw;			/* ses arguments */
    int kind[16];		/* 0 : $var ; 1 : un littéral */
    Tcl_Obj *word[16];		/* le nom de la variable, ou le littéral */
} VecPCall;

static void
VecPCallFree(void *pv)
{
    VecPCall *pc = (VecPCall *) pv;
    int k;

    if (pc == NULL) {
	return;
    }
    Tcl_DecrRefCount(pc->name);
    for (k = 0; k < pc->nw; k++) {
	Tcl_DecrRefCount(pc->word[k]);
    }
    Tcl_Free(pc);
}

/* le corps : une seule commande, f $a 2.0 $b ... ; NULL sinon */
static VecPCall *
VecPCallParse(const char *body, Tcl_Size len)
{
    Tcl_Parse parse;
    Tcl_Token *w;
    VecPCall *pc;
    const char *end;
    int k;

    if (Tcl_ParseCommand(NULL, body, len, 0, &parse) != TCL_OK) {
	return NULL;
    }
    end = parse.commandStart + parse.commandSize;
    if (parse.numWords < 2 || parse.numWords > 17
	    || TclParseAllWhiteSpace(end, (body + len) - end)
		!= (body + len) - end
	    || parse.tokenPtr->type != TCL_TOKEN_SIMPLE_WORD) {
	Tcl_FreeParse(&parse);
	return NULL;
    }
    pc = (VecPCall *) Tcl_Alloc(sizeof(VecPCall));
    memset(pc, 0, sizeof(VecPCall));
    w = parse.tokenPtr;
    pc->name = Tcl_NewStringObj(w[1].start, w[1].size);
    Tcl_IncrRefCount(pc->name);
    w += w->numComponents + 1;
    for (k = 1; k < parse.numWords; k++) {
	Tcl_Token *c = w + 1;

	if (w->type == TCL_TOKEN_SIMPLE_WORD) {
	    pc->kind[pc->nw] = 1;
	    pc->word[pc->nw] = Tcl_NewStringObj(c->start, c->size);
	} else if (w->type == TCL_TOKEN_WORD && w->numComponents == 2
		&& c->type == TCL_TOKEN_VARIABLE && c->numComponents == 1
		&& c[1].type == TCL_TOKEN_TEXT) {
	    pc->kind[pc->nw] = 0;
	    pc->word[pc->nw] = Tcl_NewStringObj(c[1].start, c[1].size);
	} else {
	    Tcl_FreeParse(&parse);
	    VecPCallFree(pc);
	    return NULL;
	}
	Tcl_IncrRefCount(pc->word[pc->nw]);
	pc->nw++;
	w += w->numComponents + 1;
    }
    Tcl_FreeParse(&parse);
    return pc;
}

/* (pour la compilation : la forme, et f une procédure typée maintenant) */
static int
VecPCallForm(Tcl_Interp *interp, const char *body, Tcl_Size len)
{
    VecPCall *pc = VecPCallParse(body, len);
    Tcl_Command cmd;
    Proc *proc;
    int ok;

    if (pc == NULL) {
	return 0;
    }
    cmd = Tcl_FindCommand(interp, Tcl_GetString(pc->name), NULL, 0);
    ok = cmd != NULL && (proc = TclIsProc((Command *) cmd)) != NULL
	    && proc->typedSig != NULL;
    VecPCallFree(pc);
    return ok;
}

/* le graphe sur nl éléments (in : nin × VPC_LANES, val : nnode ×
 * VPC_LANES) ; 0 si un nœud refuse pour un élément */
static int
SLNodesRunN(const SLProg *p, const double *in, double *val, int nl)
{
    int i, l;

    for (i = 0; i < p->nnode; i++) {
	const SLNode *n = &p->node[i];
	double *r = val + (size_t) i * VPC_LANES;
	const double *x = (n->a >= 0) ? val + (size_t) n->a * VPC_LANES : NULL;
	const double *y = (n->b >= 0) ? val + (size_t) n->b * VPC_LANES : NULL;

	switch (n->op) {
	case MD_VAR:
	    memcpy(r, in + (size_t) n->a * VPC_LANES, nl * sizeof(double));
	    continue;
	case MD_CONST:
	    for (l = 0; l < nl; l++) {
		r[l] = n->k;
	    }
	    continue;
	case MD_NEG:
	    for (l = 0; l < nl; l++) {
		r[l] = -x[l];
	    }
	    continue;
	case MD_ADD:
	    for (l = 0; l < nl; l++) {
		r[l] = x[l] + y[l];
	    }
	    break;
	case MD_SUB:
	    for (l = 0; l < nl; l++) {
		r[l] = x[l] - y[l];
	    }
	    break;
	case MD_MUL:
	    for (l = 0; l < nl; l++) {
		r[l] = x[l] * y[l];
	    }
	    break;
	case MD_DIV:
	    for (l = 0; l < nl; l++) {
		if (y[l] == 0.0) {
		    return 0;
		}
		r[l] = x[l] / y[l];
	    }
	    break;
	default: {
	    /* les autres (puissance, fonctions) : un élément à la fois,
	     * exactement comme SLNodesRun */
	    SLProg one;
	    SLNode nd[3];
	    double v[3], in1[2];

	    for (l = 0; l < nl; l++) {
		memset(&one, 0, sizeof(one));
		nd[0].op = MD_VAR; nd[0].a = 0; nd[0].b = -1; nd[0].fn = 0;
		nd[1].op = MD_VAR; nd[1].a = 1; nd[1].b = -1; nd[1].fn = 0;
		nd[2] = *n;
		nd[2].a = 0;
		nd[2].b = (n->b >= 0) ? 1 : -1;
		in1[0] = x[l];
		in1[1] = (y != NULL) ? y[l] : 0.0;
		one.node = nd;
		one.nnode = 3;
		if (!SLNodesRun(&one, in1, v)) {
		    return 0;
		}
		r[l] = v[2];
	    }
	    continue;
	}
	}
	for (l = 0; l < nl; l++) {
	    if (isnan(r[l]) || isinf(r[l])) {
		return 0;
	    }
	}
    }
    return 1;
}

/* toutes les feuilles de la valeur o (une structure de type t en objets,
 * un niveau de scalaires en cases) dans buf, dans l'ordre ; 0 si l'une
 * n'est pas un double */
static int
SLFlatten(const TclType *t, Tcl_Obj *o, double *buf, int *pos, int depth)
{
    Tcl_Obj **ev;
    Tcl_Size cl, k, n;
    MNum m;

    if (depth > 8) {
	return 0;
    }
    o = TCL_ANNOT_CONTENT(o);
    if (t->kind == TCLT_DOUBLE) {
	if (!MNumOf(o, &m) || m.isD != 1) {
	    return 0;
	}
	buf[(*pos)++] = m.d;
	return 1;
    }
    n = SLCount(t);
    if (t->kind == TCLT_LIST && t->elem->kind == TCLT_DOUBLE) {
	const unsigned char *cd;
	size_t cs;
	int ck, cz;

	if (TclCompactScalarInfo(o, &cl, &cd, &cs, &ck, &cz)) {
	    if (cl != n) {
		return 0;
	    }
	    for (k = 0; k < n; k++) {
		if (!VecCellNum(cd + (size_t) k * cs, ck, cz, &m)
			|| m.isD != 1) {
		    return 0;
		}
		buf[(*pos)++] = m.d;
	    }
	    return 1;
	}
    }
    if (Tcl_ListObjGetElements(NULL, o, &cl, &ev) != TCL_OK || cl != n) {
	return 0;
    }
    for (k = 0; k < n; k++) {
	const TclType *ct = SLChild(t, (int) k);
	Tcl_Obj *e = ev[k];

	if (ct->kind == TCLT_DOUBLE) {
	    /* (une feuille : sans appel, le plus souvent un double) */
	    e = TCL_ANNOT_CONTENT(e);
	    if (e->typePtr == &tclDoubleType
		    && !isnan(e->internalRep.doubleValue)) {
		buf[(*pos)++] = e->internalRep.doubleValue;
		continue;
	    }
	    if (!MNumOf(e, &m) || m.isD != 1) {
		return 0;
	    }
	    buf[(*pos)++] = m.d;
	    continue;
	}
	if (!SLFlatten(ct, e, buf, pos, depth + 1)) {
	    return 0;
	}
    }
    return 1;
}

static int
VecProcLoop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Interp *iPtr = (Interp *) interp;
    VecSlot *sl;
    VecPCall *pc;
    Tcl_Obj **vv, **ev, *inv[16], *res = NULL, *varName = NULL;
    Tcl_Size nv, n, i, k;
    Tcl_Command cmd;
    Proc *cproc;
    TclTypedSig *csig;
    SLProg *p;
    size_t uid, gen = 0;
    int loopArg[16], rc = TCL_CONTINUE, l, nl, *flatOff = NULL;
    int fsize[16];
    TclType *ctp[16];
    double *in = NULL, *val = NULL, out[64], *fbuf[16] = {NULL};

    if (!isLmap || objc != 4 || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || VecEnv(VEC_ENV_NOVECLOOP) || VecEnv(VEC_ENV_NOSTRAIGHT)
	    || iPtr->tracePtr != NULL || iPtr->tracesForbiddingInline > 0) {
	return TCL_CONTINUE;
    }
    if (Tcl_ListObjGetElements(NULL, objv[1], &nv, &vv) != TCL_OK
	    || nv != 1) {
	return TCL_CONTINUE;
    }
    /* le nom copié : la liste des noms (un littéral) change de forme quand
     * le nom sert à chercher la variable, et libère ses éléments */
    {
	const char *vn = Tcl_GetString(vv[0]);

	if (strpbrk(vn, "{}()") != NULL) {
	    return TCL_CONTINUE;	/* typée, ou un élément de tableau */
	}
	varName = Tcl_NewStringObj(vn, -1);
	Tcl_IncrRefCount(varName);
    }
    sl = VecSlotOf(interp, objv[3]);
    if (sl == NULL) {
	goto done;
    }
    if (sl->pcallKnown == 0) {
	Tcl_Size bl;
	const char *bs = Tcl_GetStringFromObj(objv[3], &bl);

	sl->pcall = VecPCallParse(bs, bl);
	sl->pcallKnown = 1;
    }
    pc = (VecPCall *) sl->pcall;
    if (pc == NULL || Tcl_ListObjGetElements(NULL, objv[2], &n, &ev)
	    != TCL_OK || n < VPC_MIN) {
	goto done;
    }
    /* f : une procédure typée, appelée comme le ferait le corps */
    cmd = Tcl_GetCommandFromObj(interp, pc->name);
    if (cmd == NULL || TclGetOriginalCommand(cmd) != NULL
	    || ((Command *) cmd)->tracePtr != NULL
	    || (cproc = TclIsProc((Command *) cmd)) == NULL
	    || (csig = (TclTypedSig *) cproc->typedSig) == NULL
	    || csig->n <= 0 || csig->nopts > 0 || csig->vpos >= 0
	    || csig->rest || csig->npos != csig->n || csig->unfold != 0
	    || pc->nw != csig->npos || csig->retText == NULL) {
	goto done;
    }
    for (k = 0; k < csig->n; k++) {
	if (csig->a[k].isVar || csig->a[k].optKind != OPT_NONE) {
	    goto done;
	}
    }
    if (!VecPlainVar(interp, varName)) {
	goto done;			/* une trace (posée à chaque tour), un
					 * type, un contrat */
    }
    (void) TclTypesGeneration(interp, &uid, &gen);
    SLProcCompiled(interp, cproc, Tcl_GetString(pc->name));
    p = SLGet(interp, csig, cproc->bodyPtr,
	    (Tcl_Namespace *) cproc->cmdPtr->nsPtr, gen, 0);
    if (p == NULL || !p->ok || p->nleaf > 64) {
	goto done;
    }
    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].cmd != NULL && p->dep[k].cmd->tracePtr != NULL) {
	    goto done;
	}
    }
    /* les arguments : la variable de boucle, ou une valeur lue une fois */
    memset(inv, 0, sizeof(inv));
    for (k = 0; k < pc->nw; k++) {
	TypedArg *a = &csig->a[csig->pos[k]];

	loopArg[k] = (pc->kind[k] == 0 && strcmp(Tcl_GetString(pc->word[k]),
		Tcl_GetString(varName)) == 0);
	if (loopArg[k]) {
	    continue;
	}
	if (pc->kind[k] == 1) {
	    inv[k] = pc->word[k];
	} else {
	    /* lue une fois : sans trace (lue à chaque tour sinon) */
	    Var *varPtr, *arrayPtr = NULL;

	    varPtr = TclObjLookupVarEx(interp, pc->word[k], NULL, 0, NULL, 0,
		    0, &arrayPtr);
	    if (varPtr == NULL || TclIsVarArray(varPtr)
		    || TclIsVarTraced(varPtr)
		    || (arrayPtr != NULL && TclIsVarTraced(arrayPtr))) {
		goto done;
	    }
	    inv[k] = Tcl_ObjGetVar2(interp, pc->word[k], NULL, 0);
	}
	if (inv[k] == NULL || !SLWordCheck(interp, a, inv[k], gen)) {
	    Tcl_ResetResult(interp);
	    goto done;
	}
    }
    /* chaque élément, tel quel dans ses champs */
    for (k = 0; k < pc->nw; k++) {
	if (loopArg[k]) {
	    TypedArg *a = &csig->a[csig->pos[k]];

	    for (i = 0; i < n; i++) {
		if (!SLWordCheck(interp, a, ev[i], gen)) {
		    goto done;
		}
	    }
	}
    }
    /* chaque entrée d'un argument de boucle : son rang parmi les feuilles
     * de l'argument (une valeur en objets est lue d'un coup) */
    memset(fbuf, 0, sizeof(fbuf));
    flatOff = (int *) Tcl_Alloc(((size_t) p->nin + 1) * sizeof(int));
    for (k = 0; k < pc->nw; k++) {
	ctp[k] = loopArg[k] ? csig->a[csig->pos[k]].ctp : NULL;
	fsize[k] = (ctp[k] != NULL && ctp[k]->kind != TCLT_DOUBLE)
		? SLFlatSize(ctp[k], 0) : -1;
	if (fsize[k] > 0) {
	    fbuf[k] = (double *) Tcl_Alloc((size_t) fsize[k] * VPC_LANES
		    * sizeof(double));
	}
    }
    for (k = 0; k < p->nin; k++) {
	const SLInput *ip = &p->in[k];
	Tcl_Size j = SLPosOf(csig, ip->arg);
	int off;

	flatOff[k] = -1;
	if (j >= 0 && loopArg[j] && fbuf[j] != NULL && ip->path != NULL
		&& SLTypeAt(ctp[j], ip->path, (Tcl_Size) strlen(ip->path),
		    &off) != NULL && off < fsize[j]) {
	    flatOff[k] = off;
	}
    }
    in = (double *) Tcl_Alloc(((size_t) p->nin + 1) * VPC_LANES
	    * sizeof(double));
    val = (double *) Tcl_Alloc(((size_t) p->nnode + 1) * VPC_LANES
	    * sizeof(double));
    res = Tcl_NewListObj(n, NULL);
    Tcl_IncrRefCount(res);
    for (i = 0; i < n; i += nl) {
	int fok[16][VPC_LANES];

	nl = (int) ((n - i < VPC_LANES) ? n - i : VPC_LANES);
	/* les valeurs en objets, à plat */
	for (k = 0; k < pc->nw; k++) {
	    for (l = 0; l < nl; l++) {
		int pos = 0;

		fok[k][l] = fbuf[k] != NULL && SLFlatten(ctp[k], ev[i + l],
			fbuf[k] + (size_t) l * fsize[k], &pos, 0);
	    }
	}
	for (k = 0; k < p->nin; k++) {
	    const SLInput *ip = &p->in[k];
	    Tcl_Size j = SLPosOf(csig, ip->arg);

	    if (j < 0) {
		goto done;
	    }
	    for (l = 0; l < nl; l++) {
		Tcl_Obj *o = loopArg[j] ? ev[i + l] : inv[j];

		if (flatOff[k] >= 0 && fok[j][l]) {
		    in[(size_t) k * VPC_LANES + l] =
			    fbuf[j][(size_t) l * fsize[j] + flatOff[k]];
		} else if (!SLReadInput(ip, o,
			in + (size_t) k * VPC_LANES + l)) {
		    goto done;
		}
	    }
	}
	if (!SLNodesRunN(p, in, val, nl)) {
	    goto done;
	}
	for (l = 0; l < nl; l++) {
	    Tcl_Obj *r;

	    for (k = 0; k < p->nleaf; k++) {
		out[k] = val[(size_t) p->leaf[k].root * VPC_LANES + l];
	    }
	    if ((r = SLResultObj(interp, csig, p, out)) == NULL) {
		goto done;
	    }
	    Tcl_ListObjAppendElement(NULL, res, r);
	    Tcl_DecrRefCount(r);
	}
    }
    /* la variable de boucle : le dernier élément, comme après la boucle */
    if (Tcl_ObjSetVar2(interp, varName, NULL, ev[n - 1], TCL_LEAVE_ERR_MSG)
	    == NULL) {
	rc = TCL_ERROR;
	goto done;
    }
    Tcl_SetObjResult(interp, res);
    rc = TCL_OK;
  done:
    if (varName != NULL) {
	Tcl_DecrRefCount(varName);
    }
    if (res != NULL) {
	Tcl_DecrRefCount(res);
    }
    if (in != NULL) {
	Tcl_Free(in);
    }
    if (val != NULL) {
	Tcl_Free(val);
    }
    if (flatOff != NULL) {
	Tcl_Free(flatOff);
    }
    for (k = 0; k < 16; k++) {
	if (fbuf[k] != NULL) {
	    Tcl_Free(fbuf[k]);
	}
    }
    return rc;
}

/*
 * v18n (4 décembre) : la vectorisation du graphe d'un corps de lmap.
 *
 *     lmap F $FT G $GT {( vonmises([hooke [green $F]]) + $k * [norm $G] )}
 *     lmap F $FT {vonmises $F 0.3}
 *
 * Le corps (une expression entre parenthèses, ou une seule commande, lue
 * comme ([commande])) devient un graphe, fait comme le corps d'une
 * procédure typée en ligne droite : graphe de forme de l'arbre canonique,
 * procédures développées, partage. Ses entrées : les variables de boucle
 * (une valeur par voie) et les autres variables lues (une fois, la même sur
 * toutes les voies). Une signature est faite pour lui : chaque variable un
 * champ, du type de sa valeur (le type d'une valeur typée réglée, ou
 * double pour un flottant nu) ; le retour, celui de la procédure appelée si
 * le résultat est un appel, sinon un double neuf (une opération, jamais un
 * opérande rendu tel quel). Le graphe tourne par blocs de VPC_LANES
 * éléments. Au moindre écart (un élément d'un autre type, un calcul refusé,
 * une trace, des listes de longueurs diverses), rien n'est fait : la
 * boucle ordinaire s'exécute. Après : chaque variable de boucle vaut son
 * dernier élément. Seulement si le corps appelle une procédure (le reste
 * est la voie de type map) et sans instruction (x = E ; : les variables
 * affectées seraient à écrire après la boucle).
 */

#define VG_MAXV 16		/* variables (de boucle et lues) */

typedef struct VecGraph {
    int refs, dead;
    SLShape *sh;		/* le graphe de forme du corps */
    Tcl_Obj *body;		/* le corps lu comme expression */
    int nref;			/* les noms lus ($x) */
    Tcl_Obj *ref[VG_MAXV];
    Tcl_Obj *retCmd;		/* le résultat est cet appel, ou NULL */
    int nasg;			/* les noms affectés par les instructions
				 * (écrits après la boucle) */
    Tcl_Obj *asg[VG_MAXV];
    int nin;			/* v18n : lmap v $L {lmap w $M {corps}} : le
				 * graphe est celui du corps intérieur ; ses
				 * variables w (et leurs listes M, lues une
				 * fois), 0 sinon */
    Tcl_Obj *inVar[VG_MAXV], *inList[VG_MAXV];
    int isFold;			/* v18n : le corps d'un foreach et ses plis */
    int nfold;
    Tcl_Obj *fvar[VG_MAXV];	/* (les variables d'état) */
    int fop[VG_MAXV], ffirst[VG_MAXV];
    /* le programme, pour une clé (types des champs, retour) */
    Tcl_Obj *key;
    size_t gen;
    TclTypedSig *sig;
    SLProg *p;
} VecGraph;

static void
VecGraphDrop(VecGraph *g)
{
    if (g->p != NULL) {
	SLFree(g->p);
	g->p = NULL;
    }
    if (g->sig != NULL) {
	TclTypedSigRelease(g->sig);
	g->sig = NULL;
    }
    if (g->key != NULL) {
	Tcl_DecrRefCount(g->key);
	g->key = NULL;
    }
}

static void
VecGraphFreeAny(void *pv)
{
    VecGraph *g = (VecGraph *) pv;
    int k;

    if (g == NULL || g == (VecGraph *) INT2PTR(1)) {
	return;
    }
    if (g->refs > 0) {
	g->dead = 1;			/* libéré à la fin de l'appel */
	return;
    }
    VecGraphDrop(g);
    if (g->sh != NULL) {
	SHRelease(g->sh);
    }
    if (g->body != NULL) {
	Tcl_DecrRefCount(g->body);
    }
    for (k = 0; k < g->nref; k++) {
	Tcl_DecrRefCount(g->ref[k]);
    }
    for (k = 0; k < g->nasg; k++) {
	Tcl_DecrRefCount(g->asg[k]);
    }
    for (k = 0; k < g->nin; k++) {
	Tcl_DecrRefCount(g->inVar[k]);
	Tcl_DecrRefCount(g->inList[k]);
    }
    for (k = 0; k < g->nfold; k++) {
	Tcl_DecrRefCount(g->fvar[k]);
    }
    if (g->retCmd != NULL) {
	Tcl_DecrRefCount(g->retCmd);
    }
    Tcl_Free(g);
}

/* le résultat du noeud est-il toujours une valeur neuve (comme MFresh) ? */
static int
VecGraphFresh(const SLShape *sh, int i, int depth)
{
    const SHNode *nd;

    if (i < 0 || i >= sh->nnode || depth > 64) {
	return 0;
    }
    nd = &sh->node[i];
    switch (nd->op) {
    case SH_POS:
	return VecGraphFresh(sh, nd->a, depth + 1);
    case MD_ADD: case MD_SUB: case MD_MUL: case MD_DIV: case MD_POW:
    case MD_NEG:
	return 1;
    case MD_F1: case MD_F2:
	return !(nd->fn == MF_ABS || nd->fn == MF_DOUBLE || nd->fn == MF_INT
		|| nd->fn == MF_MIN || nd->fn == MF_MAX
		|| nd->fn == MF_ROUND);
    default:
	return 0;
    }
}

/* les noms d'un sous-graphe : lus (SH_REF, op = SH_REF) ou de motif
 * (SH_PNAME), ajoutés à la liste out (sans doublon) ; 0 si trop profond */
static int
VecGraphNames(const SLShape *sh, int i, int op, Tcl_Obj *out, int depth)
{
    const SHNode *nd;
    int j;

    if (i < 0 || i >= sh->nnode) {
	return 1;
    }
    if (depth > 200) {
	return 0;
    }
    nd = &sh->node[i];
    if (nd->op == op) {
	Tcl_Obj **ev;
	Tcl_Size ne, e;

	Tcl_ListObjGetElements(NULL, out, &ne, &ev);
	for (e = 0; e < ne; e++) {
	    if (strcmp(Tcl_GetString(ev[e]), Tcl_GetString(nd->name)) == 0) {
		return 1;
	    }
	}
	Tcl_ListObjAppendElement(NULL, out, nd->name);
	return 1;
    }
    if (nd->op == SH_REF || nd->op == SH_PNAME || nd->op == SH_INT
	    || nd->op == MD_CONST) {
	return 1;
    }
    if (nd->n > 0) {
	for (j = 0; j < nd->n; j++) {
	    if (!VecGraphNames(sh, sh->kid[nd->a + j], op, out, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    }
    if (nd->op == SH_CALL || nd->op == SH_TUPLE) {
	return 1;			/* (sans fils) */
    }
    return VecGraphNames(sh, nd->a, op, out, depth + 1)
	    && VecGraphNames(sh, nd->b, op, out, depth + 1);
}

static int
VecGraphIn(Tcl_Obj *list, Tcl_Obj *name)
{
    Tcl_Obj **ev;
    Tcl_Size ne, e;

    Tcl_ListObjGetElements(NULL, list, &ne, &ev);
    for (e = 0; e < ne; e++) {
	if (strcmp(Tcl_GetString(ev[e]), Tcl_GetString(name)) == 0) {
	    return 1;
	}
    }
    return 0;
}

/* la forme du corps, lue une fois : NULL si ce n'est pas un graphe (pas
 * d'appel, hors de la ligne droite, une variable lue avant d'être
 * affectée...) */
/*
 * v18n (4 décembre) : foreach et ses plis. Le corps (une expression TIP 759)
 * est une suite d'instructions ; certaines sont des plis :
 *
 *     s = $s + E      s = E + $s      s = $s * E      s = E * $s
 *     s = min($s, E)  s = min(E, $s)  s = max($s, E)  s = max(E, $s)
 *
 * où E ne lit pas s. Chaque pli devient, dans un corps réécrit sur l'arbre
 * canonique, l'instruction VGfK = E ; le résultat du corps réécrit est le
 * tuple des VGfK (des noms que le corps ne doit pas employer). Le graphe de ce corps calcule donc les E de chaque
 * élément, par blocs ; les plis sont appliqués ensuite, en C, dans l'ordre
 * des éléments : chaque addition est celle de la boucle, le résultat est le
 * même au bit près. Une variable d'état ne doit être lue nulle part
 * ailleurs dans le corps (sinon l'état d'un tour servirait à un calcul
 * élément par élément) ; l'expression finale du corps, dont la valeur est
 * jetée, est gardée comme une instruction (ses erreurs comptent), sauf si
 * elle n'est que la lecture d'une variable d'état.
 */

static VecGraph *VecGraphBuild(Tcl_Interp *interp, const char *s,
	const char *e, int mode);

#define VG_FOLD_ADD 1
#define VG_FOLD_MUL 2
#define VG_FOLD_MIN 3
#define VG_FOLD_MAX 4

/* le sous-arbre t nomme-t-il la variable name (${name}, ${name(…)},
 * $name dans le texte d'une commande) ? par excès */
static int
VGMentions(Tcl_Obj *t, const char *name)
{
    const char *s = Tcl_GetString(t), *p;
    size_t nl = strlen(name);

    for (p = strchr(s, '$'); p != NULL; p = strchr(p + 1, '$')) {
	const char *q = p + 1;

	if (*q == '{') {
	    q++;
	}
	if (strncmp(q, name, nl) == 0 && !MIdent(q[nl])) {
	    return 1;
	}
    }
    return 0;
}

/* la feuille t est-elle exactement ${name} ? */
static int
VGIsRef(Tcl_Obj *t, const char *name)
{
    Tcl_Size l;
    const char *s = Tcl_GetStringFromObj(t, &l);
    size_t nl = strlen(name);

    return (size_t) l == nl + 3 && s[0] == '$' && s[1] == '{'
	    && strncmp(s + 2, name, nl) == 0 && s[l - 1] == '}';
}

/* les parties d'une chaîne de « ; » (à gauche), dans l'ordre */
static int
VGFlatSemi(Tcl_Obj *t, Tcl_Obj *out, int depth)
{
    Tcl_Obj **ev;
    Tcl_Size n;

    if (depth > 400) {
	return 0;
    }
    if (Tcl_GetCharLength(t) == 0) {
	return 1;			/* (un ; final) */
    }
    if (Tcl_ListObjGetElements(NULL, t, &n, &ev) != TCL_OK) {
	return 0;
    }
    if (n == 3 && strcmp(Tcl_GetString(ev[1]), ";") == 0) {
	return VGFlatSemi(ev[0], out, depth + 1)
		&& VGFlatSemi(ev[2], out, depth + 1);
    }
    Tcl_ListObjAppendElement(NULL, out, t);
    return 1;
}

/*
 * La réécriture : le texte du corps réécrit, ou NULL (pas un pli, ou une
 * forme refusée). Les plis trouvés : nf, leurs variables, opérations et
 * ordres (first : $s est le premier opérande).
 */
static Tcl_Obj *
VGFoldRewrite(Tcl_Interp *interp, const char *s, Tcl_Size len, int *nfp,
	Tcl_Obj **fvar, int *fop, int *ffirst)
{
    Tcl_Parse parse;
    Tcl_Obj *t = NULL, *parts, **pv, *chain = NULL, *text = NULL;
    Tcl_Size np, k;
    int nf = 0, j, ok = 1;

    if (Tcl_ParseExpr(NULL, s, len, &parse) != TCL_OK) {
	return NULL;
    }
    if (parse.numTokens > 0) {
	t = CEParseTok(NULL, parse.tokenPtr, 0, 0);
    }
    Tcl_FreeParse(&parse);
    if (t == NULL) {
	return NULL;
    }
    Tcl_IncrRefCount(t);
    parts = Tcl_NewObj();
    Tcl_IncrRefCount(parts);
    if (!VGFlatSemi(t, parts, 0)) {
	goto fail;
    }
    if (strstr(Tcl_GetString(t), "VGf") != NULL
	    || strstr(Tcl_GetString(t), "VGe") != NULL) {
	goto fail;			/* (nos noms : le corps les emploie) */
    }
    Tcl_ListObjGetElements(NULL, parts, &np, &pv);
    /* les plis */
    for (k = 0; k < np && ok; k++) {
	Tcl_Obj **ev, **vv, *E = NULL, *nw[3];
	Tcl_Size n, vn, nl;
	const char *name, *op;
	int kind = 0, first = 0;

	if (Tcl_ListObjGetElements(NULL, pv[k], &n, &ev) != TCL_OK || n != 3
		|| strcmp(Tcl_GetString(ev[1]), "=") != 0) {
	    continue;
	}
	name = Tcl_GetStringFromObj(ev[0], &nl);
	if (!MName(name, nl) || Tcl_ListObjGetElements(NULL, ev[2], &vn, &vv)
		!= TCL_OK || vn != 3) {
	    continue;
	}
	op = Tcl_GetString(vv[1]);
	if ((strcmp(op, "+") == 0 || strcmp(op, "*") == 0)
		&& Tcl_GetCharLength(vv[0]) > 0) {
	    kind = (op[0] == '+') ? VG_FOLD_ADD : VG_FOLD_MUL;
	    if (VGIsRef(vv[0], name) && !VGMentions(vv[2], name)) {
		E = vv[2];
		first = 1;
	    } else if (VGIsRef(vv[2], name) && !VGMentions(vv[0], name)) {
		E = vv[0];
	    }
	} else if ((strcmp(op, "min") == 0 || strcmp(op, "max") == 0)
		&& Tcl_GetCharLength(vv[0]) == 0) {
	    Tcl_Obj **av;
	    Tcl_Size an;

	    kind = (op[1] == 'i') ? VG_FOLD_MIN : VG_FOLD_MAX;
	    if (Tcl_ListObjGetElements(NULL, vv[2], &an, &av) == TCL_OK
		    && an == 3 && strcmp(Tcl_GetString(av[1]), ",") == 0) {
		Tcl_Obj **a0;
		Tcl_Size a0n;

		/* (deux arguments : le premier n'est pas une chaîne de ,) */
		if (Tcl_ListObjGetElements(NULL, av[0], &a0n, &a0) == TCL_OK
			&& !(a0n == 3 && strcmp(Tcl_GetString(a0[1]), ",")
			== 0)) {
		    if (VGIsRef(av[0], name) && !VGMentions(av[2], name)) {
			E = av[2];
			first = 1;
		    } else if (VGIsRef(av[2], name)
			    && !VGMentions(av[0], name)) {
			E = av[0];
		    }
		}
	    }
	}
	if (E == NULL) {
	    continue;
	}
	if (nf == VG_MAXV) {
	    ok = 0;
	    break;
	}
	for (j = 0; j < nf; j++) {
	    if (strcmp(Tcl_GetString(fvar[j]), name) == 0) {
		ok = 0;			/* (deux plis du même état) */
	    }
	}
	fvar[nf] = Tcl_NewStringObj(name, nl);
	Tcl_IncrRefCount(fvar[nf]);
	fop[nf] = kind;
	ffirst[nf] = first;
	nw[0] = Tcl_ObjPrintf("VGf%d", nf);
	nw[1] = Tcl_NewStringObj("=", 1);
	nw[2] = E;
	{
	    Tcl_Obj *np1 = Tcl_NewListObj(3, nw);

	    Tcl_ListObjReplace(NULL, parts, k, 1, 1, &np1);
	}
	Tcl_ListObjGetElements(NULL, parts, &np, &pv);
	nf++;
    }
    if (!ok || nf == 0) {
	goto fail;
    }
    /* aucune variable d'état lue ailleurs ; la dernière partie, si ce
     * n'est pas une affectation, devient une instruction (ou disparaît :
     * la lecture d'un état) */
    for (k = 0; k < np && ok; k++) {
	Tcl_Obj **ev;
	Tcl_Size n;
	int isAsg = Tcl_ListObjGetElements(NULL, pv[k], &n, &ev) == TCL_OK
		&& n == 3 && strcmp(Tcl_GetString(ev[1]), "=") == 0;
	Tcl_Obj *val = isAsg ? ev[2] : pv[k], *part = pv[k];

	if (!isAsg) {
	    for (j = 0; j < nf; j++) {
		if (VGIsRef(pv[k], Tcl_GetString(fvar[j]))) {
		    break;
		}
	    }
	    if (j < nf) {
		continue;		/* (la lecture d'un état : jetée) */
	    }
	    if (k < np - 1) {
		ok = 0;			/* (une expression au milieu) */
		break;
	    }
	    {
		Tcl_Obj *nw[3];

		nw[0] = Tcl_NewStringObj("VGe", -1);
		nw[1] = Tcl_NewStringObj("=", 1);
		nw[2] = pv[k];
		part = Tcl_NewListObj(3, nw);
	    }
	} else {
	    /* (un état affecté hors de son pli : non) */
	    for (j = 0; j < nf; j++) {
		if (strcmp(Tcl_GetString(ev[0]), Tcl_GetString(fvar[j]))
			== 0) {
		    ok = 0;
		}
	    }
	}
	for (j = 0; j < nf && ok; j++) {
	    if (VGMentions(val, Tcl_GetString(fvar[j]))) {
		ok = 0;
	    }
	}
	if (!ok) {
	    break;
	}
	if (chain == NULL) {
	    chain = part;
	} else {
	    Tcl_Obj *nw[3];

	    nw[0] = chain;
	    nw[1] = Tcl_NewStringObj(";", 1);
	    nw[2] = part;
	    chain = Tcl_NewListObj(3, nw);
	}
    }
    if (!ok || chain == NULL) {
	if (chain != NULL) {
	    Tcl_DecrRefCount(Tcl_NewListObj(1, &chain));
	}
	goto fail;
    }
    /* le résultat : les E, dans l'ordre des plis */
    {
	Tcl_Obj *res = NULL, *nw[3];

	for (j = 0; j < nf; j++) {
	    Tcl_Obj *r = Tcl_ObjPrintf("${VGf%d}", j);

	    if (res == NULL) {
		res = r;
	    } else {
		nw[0] = res;
		nw[1] = Tcl_NewStringObj(",", 1);
		nw[2] = r;
		res = Tcl_NewListObj(3, nw);
	    }
	}
	if (nf > 1) {
	    nw[0] = Tcl_NewObj();
	    nw[1] = Tcl_NewStringObj("()", 2);
	    nw[2] = res;
	    res = Tcl_NewListObj(3, nw);
	}
	nw[0] = chain;
	nw[1] = Tcl_NewStringObj(";", 1);
	nw[2] = res;
	chain = Tcl_NewListObj(3, nw);
    }
    Tcl_IncrRefCount(chain);
    {
	Tcl_Obj *tx = SHTreeText(interp, chain, 0);

	if (tx != NULL) {
	    Tcl_IncrRefCount(tx);
	    text = Tcl_ObjPrintf("(%s)", Tcl_GetString(tx));
	    Tcl_DecrRefCount(tx);
	}
    }
    Tcl_DecrRefCount(chain);
    if (text == NULL) {
	goto fail;
    }
    Tcl_DecrRefCount(parts);
    Tcl_DecrRefCount(t);
    *nfp = nf;
    return text;

  fail:
    for (j = 0; j < nf; j++) {
	Tcl_DecrRefCount(fvar[j]);
    }
    *nfp = 0;
    Tcl_DecrRefCount(parts);
    Tcl_DecrRefCount(t);
    return NULL;
}

/* le corps d'un foreach : ses plis réécrits, puis son graphe */
static VecGraph *
VecGraphParseFold(Tcl_Interp *interp, const char *s, const char *e)
{
    Tcl_Obj *fvar[VG_MAXV], *text;
    int fop[VG_MAXV], ffirst[VG_MAXV], nf = 0, k;
    VecGraph *g;
    Tcl_Size tl;
    const char *t;

    if (s == e || *s != '(') {
	return NULL;
    }
    text = VGFoldRewrite(interp, s, e - s, &nf, fvar, fop, ffirst);
    if (text == NULL) {
	return NULL;
    }
    Tcl_IncrRefCount(text);
    t = Tcl_GetStringFromObj(text, &tl);
    g = VecGraphBuild(interp, t, t + tl, 2);
    Tcl_DecrRefCount(text);
    if (g == NULL) {
	for (k = 0; k < nf; k++) {
	    Tcl_DecrRefCount(fvar[k]);
	}
	return NULL;
    }
    g->isFold = 1;
    g->nfold = nf;
    for (k = 0; k < nf; k++) {
	g->fvar[k] = fvar[k];
	g->fop[k] = fop[k];
	g->ffirst[k] = ffirst[k];
    }
    /* un état n'est ni lu ni affecté ailleurs ; min et max : E neuf
     * (min rend un opérande tel quel : l'état reçoit E) */
    for (k = 0; k < nf; k++) {
	int j;

	for (j = 0; j < g->nref; j++) {
	    if (strcmp(Tcl_GetString(g->ref[j]), Tcl_GetString(fvar[k]))
		    == 0) {
		goto bad;
	    }
	}
	for (j = 0; j < g->nasg; j++) {
	    if (strcmp(Tcl_GetString(g->asg[j]), Tcl_GetString(fvar[k]))
		    == 0) {
		goto bad;
	    }
	}
	if (fop[k] == VG_FOLD_MIN || fop[k] == VG_FOLD_MAX) {
	    char nm[24];

	    snprintf(nm, sizeof(nm), "VGf%d", k);
	    for (j = 0; j < g->sh->nstmt; j++) {
		const SHNode *pn = &g->sh->node[g->sh->stmtPat[j]];

		if (pn->op == SH_PNAME
			&& strcmp(Tcl_GetString(pn->name), nm) == 0) {
		    break;
		}
	    }
	    if (j == g->sh->nstmt
		    || !VecGraphFresh(g->sh, g->sh->stmtVal[j], 0)) {
		goto bad;
	    }
	}
    }
    return g;

  bad:
    VecGraphFreeAny(g);
    return NULL;
}

static VecGraph *VecGraphBuild(Tcl_Interp *interp, const char *s,
	const char *e, int mode);

/*
 * v18n : la forme du corps. Une boucle imbriquée, lmap w1 $M1 ?w2 $M2 ...?
 * {corps} (une seule commande, les listes des variables simples) : le
 * graphe est celui du corps intérieur, et chaque voie est une paire
 * (élément extérieur, élément intérieur) ; les listes intérieures sont
 * lues une fois (elles ne doivent pas dépendre de la boucle extérieure).
 */
static VecGraph *VecGraphParseFold(Tcl_Interp *interp, const char *s,
	const char *e);

static VecGraph *
VecGraphParse(Tcl_Interp *interp, Tcl_Obj *bodyObj, int isLmap)
{
    Tcl_Size len;
    const char *s = Tcl_GetStringFromObj(bodyObj, &len), *e = s + len;
    Tcl_Parse parse;
    Tcl_Token *w;
    Tcl_Obj *iv[VG_MAXV], *il[VG_MAXV];
    VecGraph *g = NULL;
    const char *bs = NULL, *be = NULL, *end;
    int k, ni = 0, ok;

    while (s < e && isspace(UCHAR(*s))) {
	s++;
    }
    while (e > s && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (!isLmap) {
	return VecGraphParseFold(interp, s, e);
    }
    if (e - s < 5 || strncmp(s, "lmap", 4) != 0 || !isspace(UCHAR(s[4]))) {
	return VecGraphBuild(interp, s, e, 0);
    }
    if (Tcl_ParseCommand(NULL, s, e - s, 0, &parse) != TCL_OK) {
	return NULL;
    }
    end = parse.commandStart + parse.commandSize;
    ok = parse.numWords >= 4 && (parse.numWords % 2) == 0
	    && parse.numWords - 2 <= 2 * VG_MAXV && parse.commentSize == 0
	    && TclParseAllWhiteSpace(end, e - end) == e - end
	    && parse.tokenPtr->type == TCL_TOKEN_SIMPLE_WORD;
    w = parse.tokenPtr;
    for (k = 1; ok && k < parse.numWords; k++) {
	Tcl_Token *c;

	w += w->numComponents + 1;
	c = w + 1;
	if (k == parse.numWords - 1) {
	    /* le corps intérieur : entre accolades */
	    ok = w->type == TCL_TOKEN_SIMPLE_WORD && w->start[0] == '{';
	    bs = c->start;
	    be = c->start + c->size;
	} else if (k % 2 == 1) {
	    /* une variable : un nom simple */
	    ok = w->type == TCL_TOKEN_SIMPLE_WORD && c->size > 0
		    && MName(c->start, c->size);
	    if (ok) {
		iv[ni] = Tcl_NewStringObj(c->start, c->size);
	    }
	} else {
	    /* sa liste : $nom */
	    ok = w->type == TCL_TOKEN_WORD && w->numComponents == 2
		    && c->type == TCL_TOKEN_VARIABLE && c->numComponents == 1
		    && c[1].type == TCL_TOKEN_TEXT
		    && MName(c[1].start, c[1].size);
	    if (ok) {
		il[ni] = Tcl_NewStringObj(c[1].start, c[1].size);
		ni++;
	    } else {
		Tcl_DecrRefCount(Tcl_NewListObj(1, &iv[ni]));
	    }
	}
    }
    Tcl_FreeParse(&parse);
    if (ok) {
	g = VecGraphBuild(interp, bs, be, 1);
    }
    if (g != NULL) {
	for (k = 0; k < ni; k++) {
	    g->inVar[k] = iv[k];
	    g->inList[k] = il[k];
	    Tcl_IncrRefCount(iv[k]);
	    Tcl_IncrRefCount(il[k]);
	}
	g->nin = ni;
	/* une variable intérieure affectée par le corps : non */
	for (k = 0; k < g->nasg && ok; k++) {
	    int j;

	    for (j = 0; j < ni; j++) {
		if (strcmp(Tcl_GetString(g->asg[k]),
			Tcl_GetString(iv[j])) == 0) {
		    ok = 0;
		}
	    }
	}
	if (!ok) {
	    VecGraphFreeAny(g);
	    g = NULL;
	}
    } else {
	for (k = 0; k < ni; k++) {
	    Tcl_DecrRefCount(Tcl_NewListObj(1, &iv[k]));
	    Tcl_DecrRefCount(Tcl_NewListObj(1, &il[k]));
	}
    }
    return g;
}

static VecGraph *
VecGraphBuild(Tcl_Interp *interp, const char *s, const char *e, int mode)
{
    Tcl_Obj *text;
    SLShape *sh;
    VecGraph *g;
    int k, calls = 0;

    while (s < e && isspace(UCHAR(*s))) {
	s++;
    }
    while (e > s && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (s == e) {
	return NULL;
    }
    if (*s == '(') {
	text = Tcl_NewStringObj(s, e - s);
    } else {
	/* une seule commande : ([commande]) */
	Tcl_Parse parse;
	const char *end;

	if (Tcl_ParseCommand(NULL, s, e - s, 0, &parse) != TCL_OK) {
	    return NULL;
	}
	end = parse.commandStart + parse.commandSize;
	k = (parse.numWords >= 1 && parse.commentSize == 0
		&& TclParseAllWhiteSpace(end, e - end) == e - end);
	Tcl_FreeParse(&parse);
	if (!k || memchr(s, ';', (size_t) (e - s)) != NULL
		|| memchr(s, '\n', (size_t) (e - s)) != NULL) {
	    return NULL;
	}
	text = Tcl_ObjPrintf("([%.*s])", (int) (e - s), s);
    }
    Tcl_IncrRefCount(text);
    {
	Tcl_Size tl;
	const char *t = Tcl_GetStringFromObj(text, &tl);

	sh = SHBuild(interp, t, tl);
    }
    if (!sh->ok) {
	SHRelease(sh);
	Tcl_DecrRefCount(text);
	return NULL;
    }
    g = (VecGraph *) Tcl_Alloc(sizeof(VecGraph));
    memset(g, 0, sizeof(VecGraph));
    g->sh = sh;
    g->body = text;
    /* v18n : les instructions. Les noms affectés sont écrits après la
     * boucle ; aucun ne doit être lu avant d'être affecté (par sa propre
     * instruction ou une précédente) : ce serait un pli, l'état d'un tour
     * lu au suivant */
    if (sh->nstmt > 0) {
	Tcl_Obj *all = Tcl_NewObj(), *later, **ev;
	Tcl_Size ne, q;
	int bad = 0;

	Tcl_IncrRefCount(all);
	for (k = 0; k < sh->nstmt && !bad; k++) {
	    bad = !VecGraphNames(sh, sh->stmtPat[k], SH_PNAME, all, 0);
	}
	for (k = 0; k < sh->nstmt && !bad; k++) {
	    Tcl_Obj *refs = Tcl_NewObj();
	    int j;

	    Tcl_IncrRefCount(refs);
	    later = Tcl_NewObj();
	    Tcl_IncrRefCount(later);
	    for (j = k; j < sh->nstmt && !bad; j++) {
		bad = !VecGraphNames(sh, sh->stmtPat[j], SH_PNAME, later, 0);
	    }
	    bad = bad || !VecGraphNames(sh, sh->stmtVal[k], SH_REF, refs, 0);
	    Tcl_ListObjGetElements(NULL, refs, &ne, &ev);
	    for (q = 0; q < ne && !bad; q++) {
		bad = VecGraphIn(later, ev[q]);
	    }
	    Tcl_DecrRefCount(refs);
	    Tcl_DecrRefCount(later);
	}
	Tcl_ListObjGetElements(NULL, all, &ne, &ev);
	if (ne > VG_MAXV) {
	    bad = 1;
	}
	for (q = 0; q < ne && !bad; q++) {
	    g->asg[g->nasg] = ev[q];
	    Tcl_IncrRefCount(ev[q]);
	    g->nasg++;
	}
	Tcl_DecrRefCount(all);
	if (bad) {
	    VecGraphFreeAny(g);
	    return NULL;
	}
    }
    for (k = 0; k < sh->nnode; k++) {
	const SHNode *nd = &sh->node[k];
	int j;

	if (nd->op == SH_CALL) {
	    calls++;
	}
	if (nd->op != SH_REF) {
	    continue;
	}
	for (j = 0; j < g->nasg; j++) {
	    if (strcmp(Tcl_GetString(g->asg[j]), Tcl_GetString(nd->name))
		    == 0) {
		break;
	    }
	}
	if (j < g->nasg) {
	    continue;			/* (un nom affecté : une valeur du
					 * graphe) */
	}
	for (j = 0; j < g->nref; j++) {
	    if (strcmp(Tcl_GetString(g->ref[j]), Tcl_GetString(nd->name))
		    == 0) {
		break;
	    }
	}
	if (j < g->nref) {
	    continue;
	}
	if (g->nref == VG_MAXV) {
	    calls = 0;
	    break;
	}
	g->ref[g->nref] = nd->name;
	Tcl_IncrRefCount(nd->name);
	g->nref++;
    }
    if (calls == 0 && mode != 1) {
	VecGraphFreeAny(g);
	return NULL;
    }
    if (mode == 2) {
	return g;			/* (foreach : le résultat, les E) */
    }
    {
	int res = sh->result;

	/* ( s = E; $s ) : le résultat est la valeur de E */
	for (k = sh->nstmt - 1; k >= 0 && sh->node[res].op == SH_REF
		&& sh->node[res].path == NULL; k--) {
	    const SHNode *pn = &sh->node[sh->stmtPat[k]];

	    if (pn->op == SH_PNAME && strcmp(Tcl_GetString(pn->name),
		    Tcl_GetString(sh->node[res].name)) == 0) {
		res = sh->stmtVal[k];
		break;
	    }
	}
	if (sh->node[res].op == SH_CALL) {
	    g->retCmd = sh->node[res].name;
	    Tcl_IncrRefCount(g->retCmd);
	} else if (!VecGraphFresh(sh, res, 0)) {
	    VecGraphFreeAny(g);		/* un opérande rendu tel quel */
	    return NULL;
	}
    }
    return g;
}

/*
 * Une variable que la voie graphe écrit après la boucle. Comme la boucle
 * ordinaire : ni trace, ni tableau, ni contrat posé par une déclaration.
 * Une variable typée par adoption (VAR_TYPED : elle tient une valeur
 * typée) est admise : une variable de boucle si le dernier élément est une
 * valeur typée réglée (foreach remplace alors le type, sans contrôle), un
 * nom affecté si son type n'a ni prédicat ni représentation (chaque tour y
 * écrit une valeur du même type que le dernier : s'il passe, tous
 * passent).
 */
static int
VecGraphVarOk(Tcl_Interp *interp, Tcl_Obj *name, int isLoop, Tcl_Obj *last)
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
	    || (varPtr->flags & VAR_CONTRACT)) {
	return 0;
    }
    if (!(varPtr->flags & VAR_TYPED)) {
	return 1;
    }
    if (isLoop) {
	return last != NULL && TclIsAnnotated(last)
		&& TclAnnotIsSettled(last);
    }
    {
	Tcl_Obj *v = varPtr->value.objPtr;
	TclType *vt = NULL;

	return v != NULL && TclIsAnnotated(v) && TclAnnotIsSettled(v)
		&& TclAnnotInfo(v, NULL, &vt, NULL, NULL) == 1 && vt != NULL
		&& vt->pred == NULL && vt->binLink == NULL
		&& SLAllPlain(vt, 0);
    }
}

/* la variable de boucle reçoit son dernier élément, comme foreach : une
 * variable typée par adoption prend le type de l'élément */
static Tcl_Obj *
VecGraphSetLoop(Tcl_Interp *interp, Tcl_Obj *name, Tcl_Obj *last)
{
    Var *varPtr, *arrayPtr = NULL;

    varPtr = TclObjLookupVarEx(interp, name, NULL, 0, NULL, 0, 0, &arrayPtr);
    if (varPtr != NULL && (varPtr->flags & VAR_TYPED)
	    && !(varPtr->flags & VAR_CONTRACT) && TclIsAnnotated(last)
	    && TclAnnotIsSettled(last)) {
	varPtr->flags &= ~VAR_TYPED;	/* (remplacée par un élément typé) */
    }
    return Tcl_ObjSetVar2(interp, name, NULL, last, TCL_LEAVE_ERR_MSG);
}

/* le texte du type de la valeur o pour un champ : le type d'une valeur
 * typée réglée, double pour un flottant nu ; NULL sinon */
static Tcl_Obj *
VecGraphTypeOf(Tcl_Interp *interp, Tcl_Obj *o)
{
    TclType *vt = NULL;
    MNum m;

    if (TclIsAnnotated(o)) {
	if (TclAnnotIsSettled(o) && TclAnnotInfo(o, NULL, &vt, NULL, NULL) == 1
		&& vt != NULL) {
	    Tcl_Obj *t = Tcl_NewStringObj(vt->name, -1);	/* (son nom : le
							 * même type) */

	    Tcl_IncrRefCount(t);
	    return t;
	}
	return NULL;
    }
    (void) interp;
    if (MNumOf(o, &m) && m.isD == 1) {
	Tcl_Obj *t = Tcl_NewStringObj("double", 6);

	Tcl_IncrRefCount(t);
	return t;
    }
    return NULL;
}

/* (pour la compilation : un graphe, et chacun de ses appels une procédure
 * typée maintenant) */
static int
VecGraphForm(Tcl_Interp *interp, const char *body, Tcl_Size len,
	int isLmap)
{
    Tcl_Obj *b;
    VecGraph *g;
    int ok = 0, k;

    if (VecEnv(VEC_ENV_NOGRAPH)) {
	return 0;
    }
    b = Tcl_NewStringObj(body, len);
    Tcl_IncrRefCount(b);
    g = VecGraphParse(interp, b, isLmap);
    Tcl_DecrRefCount(b);
    if (g == NULL) {
	return 0;
    }
    ok = 1;				/* (VecGraphParse : au moins un appel,
					 * sauf une boucle imbriquée) */
    for (k = 0; k < g->sh->nnode; k++) {
	const SHNode *nd = &g->sh->node[k];
	Tcl_Command cmd;
	Proc *proc;

	if (nd->op != SH_CALL) {
	    continue;
	}
	cmd = Tcl_FindCommand(interp, Tcl_GetString(nd->name), NULL, 0);
	ok = cmd != NULL && (proc = TclIsProc((Command *) cmd)) != NULL
		&& proc->typedSig != NULL;
	if (!ok) {
	    break;
	}
    }
    VecGraphFreeAny(g);
    return ok;
}

static int
VecGraphLoop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Interp *iPtr = (Interp *) interp;
    VecSlot *sl;
    VecGraph *g = NULL;
    Tcl_Obj *names[2 * VG_MAXV], **lev[2 * VG_MAXV], *inv[VG_MAXV];
    Tcl_Obj *ttx[VG_MAXV], *res = NULL, *key = NULL, *cur = NULL;
    Tcl_Size nloop, nall, n = -1, m = 1, N, i, k;
    int ldim[2 * VG_MAXV];		/* 0 : boucle extérieure ; 1 :
					 * intérieure (v18n) */
    int isLoop[VG_MAXV], loopOf[VG_MAXV], rc = TCL_CONTINUE, l, nl, *flatOff
	    = NULL, fsize[VG_MAXV];
    TclType *ctp[VG_MAXV];
    TclTypedSig *sig;
    SLProg *p;
    size_t uid, gen = 0;
    double *in = NULL, *val = NULL, out[64], *fbuf[VG_MAXV];
    double *invIn = NULL;		/* v18n : les entrées fixes, lues une
					 * fois */
    unsigned char *fok[VG_MAXV];	/* (mise à plat réussie, par élément) */
    /* v18n : les plis d'un foreach : l'état, celui d'avant le dernier
     * tour, la source d'un min/max (-1 : la valeur d'origine) */
    Tcl_Obj *forig[VG_MAXV];
    double fcur[VG_MAXV], fprev[VG_MAXV];
    Tcl_Size fwin[VG_MAXV], fprevWin[VG_MAXV];
    int nfo = 0;

    memset(names, 0, sizeof(names));
    memset(ttx, 0, sizeof(ttx));
    memset(fbuf, 0, sizeof(fbuf));
    memset(fok, 0, sizeof(fok));
    memset(forig, 0, sizeof(forig));
    if (objc < 4 || (objc % 2) != 0
	    || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || VecEnv(VEC_ENV_NOVECLOOP) || VecEnv(VEC_ENV_NOSTRAIGHT)
	    || VecEnv(VEC_ENV_NOGRAPH)
	    || iPtr->tracePtr != NULL || iPtr->tracesForbiddingInline > 0) {
	return TCL_CONTINUE;
    }
    nloop = (objc - 2) / 2;
    if (nloop > VG_MAXV) {
	return TCL_CONTINUE;
    }
    sl = VecSlotOf(interp, objv[objc - 1]);
    if (sl == NULL) {
	return TCL_CONTINUE;
    }
    if (sl->graph == NULL) {
	sl->graph = VecGraphParse(interp, objv[objc - 1], isLmap);
	if (sl->graph == NULL) {
	    sl->graph = INT2PTR(1);	/* (pas un graphe : connu) */
	}
    }
    if (sl->graph == INT2PTR(1)) {
	return TCL_CONTINUE;
    }
    g = (VecGraph *) sl->graph;
    if (g->isFold == isLmap) {
	return TCL_CONTINUE;		/* (un corps lu pour l'autre boucle) */
    }
    g->refs++;
    /* les variables de boucle (un nom chacune, copié : la liste des noms
     * change de forme quand le nom sert à chercher la variable) */
    for (k = 0; k < nloop; k++) {
	Tcl_Obj **vv;
	Tcl_Size nv, ml;
	const char *vn;

	if (Tcl_ListObjGetElements(NULL, objv[1 + 2 * k], &nv, &vv) != TCL_OK
		|| nv != 1) {
	    goto done;
	}
	vn = Tcl_GetString(vv[0]);
	if (strpbrk(vn, "{}()") != NULL || strstr(vn, "::") != NULL
		|| strcmp(vn, "args") == 0) {
	    goto done;
	}
	names[k] = Tcl_NewStringObj(vn, -1);
	Tcl_IncrRefCount(names[k]);
	ldim[k] = 0;
	if (Tcl_ListObjGetElements(NULL, objv[2 + 2 * k], &ml, &lev[k])
		!= TCL_OK || (n >= 0 && ml != n) || ml == 0
		|| !VecGraphVarOk(interp, names[k], 1, lev[k][ml - 1])) {
	    goto done;
	}
	n = ml;
    }
    m = 1;
    nall = nloop;
    /* v18n : une boucle intérieure ; ses listes, lues une fois, ne sont ni
     * des variables de boucle ni des noms affectés */
    for (k = 0; k < g->nin; k++) {
	Tcl_Obj *lv, **ev;
	Tcl_Size j, ne;
	Var *varPtr, *arrayPtr = NULL;

	for (j = 0; j < nall; j++) {
	    if (strcmp(Tcl_GetString(names[j]), Tcl_GetString(g->inVar[k]))
		    == 0 || strcmp(Tcl_GetString(names[j]),
		    Tcl_GetString(g->inList[k])) == 0) {
		goto done;
	    }
	}
	for (j = 0; j < g->nin; j++) {
	    if (strcmp(Tcl_GetString(g->inVar[j]),
		    Tcl_GetString(g->inList[k])) == 0) {
		goto done;
	    }
	}
	for (j = 0; j < g->nasg; j++) {
	    if (strcmp(Tcl_GetString(g->asg[j]),
		    Tcl_GetString(g->inList[k])) == 0) {
		goto done;
	    }
	}
	varPtr = TclObjLookupVarEx(interp, g->inList[k], NULL, 0, NULL, 0,
		0, &arrayPtr);
	if (varPtr == NULL || TclIsVarArray(varPtr) || TclIsVarTraced(varPtr)
		|| (arrayPtr != NULL && TclIsVarTraced(arrayPtr))
		|| (lv = Tcl_ObjGetVar2(interp, g->inList[k], NULL, 0)) == NULL
		|| Tcl_ListObjGetElements(NULL, lv, &ne, &ev) != TCL_OK
		|| ne == 0 || (k > 0 && ne != m)) {
	    Tcl_ResetResult(interp);
	    goto done;
	}
	m = ne;
	names[nall] = g->inVar[k];
	Tcl_IncrRefCount(names[nall]);
	lev[nall] = ev;
	ldim[nall] = 1;
	if (!VecGraphVarOk(interp, names[nall], 1, ev[ne - 1])) {
	    nall++;
	    goto done;
	}
	nall++;
    }
    N = n * m;
    if (N < VPC_MIN) {
	goto done;
    }
    /* v18n : les états des plis : là, des nombres, sans trace ni contrat,
     * pas des variables de boucle */
    for (k = 0; k < g->nfold; k++) {
	Tcl_Obj *o;
	MNum mn;
	Tcl_Size j;

	for (j = 0; j < nall; j++) {
	    if (strcmp(Tcl_GetString(names[j]), Tcl_GetString(g->fvar[k]))
		    == 0) {
		goto done;
	    }
	}
	if (!VecGraphVarOk(interp, g->fvar[k], 0, NULL)
		|| (o = Tcl_ObjGetVar2(interp, g->fvar[k], NULL, 0)) == NULL) {
	    Tcl_ResetResult(interp);
	    goto done;
	}
	if (!MNumOf(TCL_ANNOT_CONTENT(o), &mn)) {
	    goto done;
	}
	if (mn.isD) {
	    fcur[k] = mn.d;
	} else if (mn.w > ((Tcl_WideInt) 1 << 53)
		|| mn.w < -((Tcl_WideInt) 1 << 53)) {
	    goto done;			/* (un entier que le double change) */
	} else {
	    fcur[k] = (double) mn.w;
	}
	if (!isfinite(fcur[k])) {
	    goto done;
	}
	forig[k] = o;
	Tcl_IncrRefCount(o);
	fwin[k] = -1;
	nfo = k + 1;
    }
    /* les noms affectés : ni variable de boucle, ni trace, ni type, ni
     * contrat (chaque écriture de la boucle ordinaire les verrait) */
    for (k = 0; k < g->nasg; k++) {
	Tcl_Size j;

	for (j = 0; j < nall; j++) {
	    if (strcmp(Tcl_GetString(g->asg[k]), Tcl_GetString(names[j]))
		    == 0) {
		goto done;
	    }
	}
	if (strstr(Tcl_GetString(g->asg[k]), "::") != NULL
		|| !VecGraphVarOk(interp, g->asg[k], 0, NULL)) {
	    goto done;
	}
    }
    /* chaque nom lu : une variable de boucle, ou une valeur lue une fois ;
     * son type */
    key = Tcl_NewObj();
    Tcl_IncrRefCount(key);
    for (k = 0; k < g->nref; k++) {
	const char *rn = Tcl_GetString(g->ref[k]);
	Tcl_Size j;

	loopOf[k] = -1;
	for (j = 0; j < nall; j++) {
	    if (strcmp(rn, Tcl_GetString(names[j])) == 0) {
		loopOf[k] = (int) j;
	    }
	}
	isLoop[k] = (loopOf[k] >= 0);
	if (strcmp(rn, "args") == 0 || strstr(rn, "::") != NULL) {
	    goto done;
	}
	if (isLoop[k]) {
	    inv[k] = NULL;
	    ttx[k] = VecGraphTypeOf(interp, lev[loopOf[k]][0]);
	} else {
	    Var *varPtr, *arrayPtr = NULL;

	    varPtr = TclObjLookupVarEx(interp, g->ref[k], NULL, 0, NULL, 0,
		    0, &arrayPtr);
	    if (varPtr == NULL || TclIsVarArray(varPtr)
		    || TclIsVarTraced(varPtr)
		    || (arrayPtr != NULL && TclIsVarTraced(arrayPtr))) {
		goto done;
	    }
	    inv[k] = Tcl_ObjGetVar2(interp, g->ref[k], NULL, 0);
	    if (inv[k] == NULL) {
		Tcl_ResetResult(interp);
		goto done;
	    }
	    ttx[k] = VecGraphTypeOf(interp, inv[k]);
	}
	if (ttx[k] == NULL) {
	    goto done;
	}
	Tcl_AppendPrintfToObj(key, "{%s}%s ", Tcl_GetString(ttx[k]), rn);
    }
    (void) TclTypesGeneration(interp, &uid, &gen);
    /* le retour */
    if (g->isFold) {
	if (g->nfold == 1) {
	    Tcl_AppendToObj(key, "-> double", -1);
	} else {
	    Tcl_AppendPrintfToObj(key, "-> list(%d).double", g->nfold);
	}
    } else if (g->retCmd != NULL) {
	Tcl_Command cmd = Tcl_GetCommandFromObj(interp, g->retCmd);
	Proc *cproc;
	TclTypedSig *csig;

	if (cmd == NULL || TclGetOriginalCommand(cmd) != NULL
		|| (cproc = TclIsProc((Command *) cmd)) == NULL
		|| (csig = (TclTypedSig *) cproc->typedSig) == NULL
		|| csig->retText == NULL || csig->unfold != 0) {
	    goto done;
	}
	Tcl_AppendPrintfToObj(key, "-> %s", Tcl_GetString(csig->retText));
    } else {
	Tcl_AppendToObj(key, "-> double", -1);
    }
    /* le programme : celui de la même clé, à jour, ou refait */
    if (g->p == NULL || g->gen != gen || strcmp(Tcl_GetString(g->key),
	    Tcl_GetString(key)) != 0 || (g->p->ndep > 0
	    && !SLDepsOk(interp, g->p))) {
	Tcl_Obj *argl = Tcl_NewObj(), *nm;	/* {T}a; {T}b */
	void *sv = NULL;
	int typedArgs = 0, ok;
	const char *kt = Tcl_GetString(key), *arrow = strstr(kt, "-> ");

	VecGraphDrop(g);
	for (k = 0; k < g->nref; k++) {
	    Tcl_AppendPrintfToObj(argl, "%s{%s}%s", k ? "; " : "",
		    Tcl_GetString(ttx[k]), Tcl_GetString(g->ref[k]));
	}
	nm = Tcl_ObjPrintf("{%s}lmap", arrow + 3);
	Tcl_IncrRefCount(argl);
	Tcl_IncrRefCount(nm);
	ok = TclTypedProcSigNs(interp, Tcl_GetCurrentNamespace(interp), nm,
		argl, &sv, &typedArgs) == TCL_OK && sv != NULL;
	if (!ok) {
	    Tcl_ResetResult(interp);
	    if (sv != NULL) {
		TclTypedSigRelease(sv);
	    }
	    Tcl_DecrRefCount(argl);
	    Tcl_DecrRefCount(nm);
	    goto done;
	}
	Tcl_DecrRefCount(argl);
	Tcl_DecrRefCount(nm);
	sig = (TclTypedSig *) sv;
	/* le retour (le nom n'est pas une valeur notée : posé ici) */
	DecrIf(sig->retText);
	sig->retText = Tcl_NewStringObj(arrow + 3, -1);
	Tcl_IncrRefCount(sig->retText);
	sig->unfold = 0;
	sig->retTp = NULL;
	if (sig->n != g->nref || sig->npos != sig->n || sig->nopts > 0
		|| sig->rest || sig->vpos >= 0) {
	    TclTypedSigRelease(sig);
	    goto done;
	}
	sig->slBusy = 1;
	p = SLCompileEx(interp, sig, g->body, gen,
		Tcl_GetCurrentNamespace(interp), 0, g->sh);
	sig->slBusy = 0;
	g->sig = sig;
	g->p = p;
	g->gen = gen;
	g->key = key;
	Tcl_IncrRefCount(key);
    }
    sig = g->sig;
    p = g->p;
    if (p == NULL || !p->ok || p->nleaf > 64
	    || (g->isFold && p->nleaf != g->nfold)) {
	goto done;
    }
    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].cmd != NULL && p->dep[k].cmd->tracePtr != NULL) {
	    goto done;
	}
    }
    /* chaque élément, chaque valeur lue, tels quels dans leurs champs (les
     * champs sont dans l'ordre des noms lus) */
    for (k = 0; k < g->nref; k++) {
	TypedArg *a = &sig->a[sig->pos[k]];

	if (isLoop[k]) {
	    Tcl_Obj **ev = lev[loopOf[k]];
	    Tcl_Size cnt = ldim[loopOf[k]] ? m : n;

	    for (i = 0; i < cnt; i++) {
		if (!SLWordCheck(interp, a, ev[i], gen)) {
		    goto done;
		}
	    }
	} else if (!SLWordCheck(interp, a, inv[k], gen)) {
	    goto done;
	}
    }
    /* les champs en objets d'une variable de boucle, lus à plat */
    flatOff = (int *) Tcl_Alloc(((size_t) p->nin + 1) * sizeof(int));
    for (k = 0; k < g->nref; k++) {
	ctp[k] = isLoop[k] ? sig->a[sig->pos[k]].ctp : NULL;
	fsize[k] = (ctp[k] != NULL && ctp[k]->kind != TCLT_DOUBLE)
		? SLFlatSize(ctp[k], 0) : -1;
	if (fsize[k] > 0) {
	    /* une mise à plat par élément distinct : la boucle intérieure,
	     * ses m éléments une fois ; l'extérieure, ses éléments d'un
	     * bloc (au plus VPC_LANES) */
	    size_t ne = (ldim[loopOf[k]] && m > VPC_LANES) ? (size_t) m
		    : VPC_LANES;

	    fbuf[k] = (double *) Tcl_Alloc((size_t) fsize[k] * ne
		    * sizeof(double));
	    fok[k] = (unsigned char *) Tcl_Alloc(ne);
	    if (ldim[loopOf[k]]) {
		Tcl_Size e;

		for (e = 0; e < m; e++) {
		    int pos = 0;

		    fok[k][e] = (unsigned char) SLFlatten(ctp[k],
			    lev[loopOf[k]][e], fbuf[k] + (size_t) e
			    * fsize[k], &pos, 0);
		}
	    }
	}
    }
    for (k = 0; k < p->nin; k++) {
	const SLInput *ip = &p->in[k];
	Tcl_Size j = SLPosOf(sig, ip->arg);
	int off;

	flatOff[k] = -1;
	if (j < 0) {
	    goto done;
	}
	if (isLoop[j] && fbuf[j] != NULL && ip->path != NULL
		&& SLTypeAt(ctp[j], ip->path, (Tcl_Size) strlen(ip->path),
		    &off) != NULL && off < fsize[j]) {
	    flatOff[k] = off;
	}
    }
    in = (double *) Tcl_Alloc(((size_t) p->nin + 1) * VPC_LANES
	    * sizeof(double));
    invIn = (double *) Tcl_Alloc(((size_t) p->nin + 1) * sizeof(double));
    for (k = 0; k < p->nin; k++) {
	Tcl_Size j = SLPosOf(sig, p->in[k].arg);

	if (!isLoop[j] && !SLReadInput(&p->in[k], inv[j], &invIn[k])) {
	    goto done;
	}
    }
    val = (double *) Tcl_Alloc(((size_t) p->nnode + 1) * VPC_LANES
	    * sizeof(double));
    res = Tcl_NewListObj(n, NULL);
    Tcl_IncrRefCount(res);
#define VG_IDX(j_, L_) (ldim[j_] ? (L_) % m : (L_) / m)
    for (i = 0; i < N; i += nl) {
	Tcl_Size o0 = i / m;		/* (le premier élément extérieur du
					 * bloc) */

	nl = (int) ((N - i < VPC_LANES) ? N - i : VPC_LANES);
	for (k = 0; k < g->nref; k++) {
	    Tcl_Size e, o1;

	    if (fbuf[k] == NULL || ldim[loopOf[k]]) {
		continue;
	    }
	    o1 = (i + nl - 1) / m;
	    for (e = o0; e <= o1; e++) {
		int pos = 0;

		fok[k][e - o0] = (unsigned char) SLFlatten(ctp[k],
			lev[loopOf[k]][e], fbuf[k] + (size_t) (e - o0)
			* fsize[k], &pos, 0);
	    }
	}
	for (k = 0; k < p->nin; k++) {
	    const SLInput *ip = &p->in[k];
	    Tcl_Size j = SLPosOf(sig, ip->arg);
	    double *dst = in + (size_t) k * VPC_LANES;

	    if (!isLoop[j]) {
		for (l = 0; l < nl; l++) {
		    dst[l] = invIn[k];	/* (lue une fois) */
		}
		continue;
	    }
	    for (l = 0; l < nl; l++) {
		Tcl_Size ei = VG_IDX(loopOf[j], i + l);
		Tcl_Size slot = ldim[loopOf[j]] ? ei : ei - o0;

		if (flatOff[k] >= 0 && fok[j][slot]) {
		    dst[l] = fbuf[j][(size_t) slot * fsize[j] + flatOff[k]];
		} else if (!SLReadInput(ip, lev[loopOf[j]][ei], dst + l)) {
		    goto done;
		}
	    }
	}
	if (!SLNodesRunN(p, in, val, nl)) {
	    goto done;
	}
	for (l = 0; l < nl; l++) {
	    Tcl_Obj *r;

	    for (k = 0; k < p->nleaf; k++) {
		out[k] = val[(size_t) p->leaf[k].root * VPC_LANES + l];
	    }
	    if (g->isFold) {
		/* les plis, dans l'ordre des éléments */
		for (k = 0; k < g->nfold; k++) {
		    double e = out[k], c = fcur[k];

		    if (i + l == N - 1) {
			fprev[k] = c;
			fprevWin[k] = fwin[k];
		    }
		    switch (g->fop[k]) {
		    case VG_FOLD_ADD:
			c = g->ffirst[k] ? c + e : e + c;
			fwin[k] = i + l;
			break;
		    case VG_FOLD_MUL:
			c = g->ffirst[k] ? c * e : e * c;
			fwin[k] = i + l;
			break;
		    case VG_FOLD_MIN:	/* (le premier gagne à égalité) */
			if (g->ffirst[k] ? (e < c) : !(c < e)) {
			    c = e;
			    fwin[k] = i + l;
			}
			break;
		    default:
			if (g->ffirst[k] ? (e > c) : !(c > e)) {
			    c = e;
			    fwin[k] = i + l;
			}
			break;
		    }
		    if (!isfinite(c)) {
			goto done;
		    }
		    fcur[k] = c;
		}
		continue;
	    }
	    if (g->retCmd == NULL) {
		r = Tcl_NewDoubleObj(out[0]);	/* (comme expr) */
		Tcl_IncrRefCount(r);
	    } else if ((r = SLResultObj(interp, sig, p, out)) == NULL) {
		goto done;
	    }
	    if (g->nin == 0) {
		Tcl_ListObjAppendElement(NULL, res, r);
	    } else {
		/* la liste intérieure d'un élément extérieur */
		if (cur == NULL) {
		    cur = Tcl_NewListObj(m, NULL);
		    Tcl_IncrRefCount(cur);
		}
		Tcl_ListObjAppendElement(NULL, cur, r);
		if ((i + l) % m == m - 1) {
		    Tcl_ListObjAppendElement(NULL, res, cur);
		    Tcl_DecrRefCount(cur);
		    cur = NULL;
		}
	    }
	    Tcl_DecrRefCount(r);
	}
    }
#undef VG_IDX
    /* les variables de boucle : leur dernier élément, comme après la
     * boucle */
    for (k = 0; k < nloop; k++) {
	if (VecGraphSetLoop(interp, names[k], lev[k][n - 1]) == NULL) {
	    rc = TCL_ERROR;
	    goto done;
	}
    }
    /* v18n : les noms affectés par le corps : ceux du dernier tour. Le
     * corps (pur, ses variables sans trace) est exécuté une fois sur le
     * dernier élément, comme le dernier tour de la boucle : chaque
     * variable reçoit exactement ce qu'elle aurait reçu. Un échec (qui ne
     * devrait pas arriver) rend la main à la boucle ordinaire, qui refait
     * tout depuis le début. */
    /* v18n : les états des plis : celui d'avant le dernier tour (le corps
     * exécuté sur le dernier élément fait le dernier pas) */
    for (k = 0; k < g->nfold; k++) {
	Tcl_Obj *o = (fprevWin[k] < 0) ? forig[k]
		: Tcl_NewDoubleObj(fprev[k]);

	if (Tcl_ObjSetVar2(interp, g->fvar[k], NULL, o, 0) == NULL) {
	    Tcl_ResetResult(interp);
	    goto restore;
	}
    }
    if (g->nasg > 0 || g->nin > 0 || g->isFold) {
	Tcl_Obj *body = objv[objc - 1];
	int code;

	Tcl_IncrRefCount(body);
	code = Tcl_EvalObjEx(interp, body, 0);
	Tcl_DecrRefCount(body);
	if (code != TCL_OK) {
	    Tcl_ResetResult(interp);
	    goto restore;
	}
    }
    if (g->isFold) {
	Tcl_ResetResult(interp);	/* (foreach ne rend rien) */
    } else {
	Tcl_SetObjResult(interp, res);
    }
    rc = TCL_OK;
    goto done;

  restore:
    /* (rien n'a changé : les états reprennent leur valeur d'origine, la
     * boucle ordinaire refait tout) */
    for (k = 0; k < nfo; k++) {
	if (Tcl_ObjSetVar2(interp, g->fvar[k], NULL, forig[k], 0) == NULL) {
	    Tcl_ResetResult(interp);
	}
    }
  done:
    for (k = 0; k < VG_MAXV; k++) {
	if (forig[k] != NULL) {
	    Tcl_DecrRefCount(forig[k]);
	}
    }
    if (cur != NULL) {
	Tcl_DecrRefCount(cur);
    }
    for (k = 0; k < 2 * VG_MAXV; k++) {
	if (names[k] != NULL) {
	    Tcl_DecrRefCount(names[k]);
	}
    }
    for (k = 0; k < VG_MAXV; k++) {
	if (ttx[k] != NULL) {
	    Tcl_DecrRefCount(ttx[k]);
	}
	if (fbuf[k] != NULL) {
	    Tcl_Free(fbuf[k]);
	}
	if (fok[k] != NULL) {
	    Tcl_Free(fok[k]);
	}
    }
    if (key != NULL) {
	Tcl_DecrRefCount(key);
    }
    if (res != NULL) {
	Tcl_DecrRefCount(res);
    }
    if (in != NULL) {
	Tcl_Free(in);
    }
    if (invIn != NULL) {
	Tcl_Free(invIn);
    }
    if (val != NULL) {
	Tcl_Free(val);
    }
    if (flatOff != NULL) {
	Tcl_Free(flatOff);
    }
    if (g != NULL && --g->refs == 0 && g->dead) {
	g->dead = 0;
	VecGraphFreeAny(g);
    }
    return rc;
}

/* Un « return » réussi devient une erreur : ses options sont oubliées. */
static void
ResetReturn(Tcl_Interp *interp, int result)
{
    if (result == TCL_RETURN) {
	Tcl_Obj *opts = Tcl_NewObj();

	Tcl_IncrRefCount(opts);
	(void) Tcl_SetReturnOptions(interp, opts);
	Tcl_DecrRefCount(opts);
    }
}

/*
 * À la sortie du corps (TEBC, avant l'expiration des annotations du corps) :
 * le résultat d'un retour normal est casté au type de retour. Les notes du
 * résultat expirent d'abord ({T}$x reste local) ; une étiquette {/v} en
 * attente choisit la variante d'une somme.
 */
int
TclTypedProcReturn(Tcl_Interp *interp, void *sigv, int result)
{
    Interp *iPtr = (Interp *) interp;
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Obj *res, *lab = NULL, *base, *pushed, *out = NULL;
    int rc;

    if (sig == NULL || sig->retText == NULL
	    || iPtr->varFramePtr->tailcallPtr != NULL) {
	return result;			/* tailcall : le résultat viendra après */
    }
    if (!(result == TCL_OK || (result == TCL_RETURN
	    && iPtr->returnLevel == 1 && iPtr->returnCode == TCL_OK))) {
	return result;
    }
    res = Tcl_GetObjResult(interp);
    if (!TclIsAnnotated(res)) {
	/* v16s : un produit de scalaires rendu en liste nue ( $x, $y ) :
	 * ses champs vérifiés un à un ; {*}T le rend tel quel */
	size_t uid, gen = 0;		/* (initialisé : -Wmaybe-uninitialized sous MinGW) */
	TclType *rt;
	Tcl_Obj *q;

	(void) TclTypesGeneration(interp, &uid, &gen);
	if (sig->retTp == NULL || sig->retGen != gen) {
	    sig->retTp = TclAnnotTypeOf(interp, sig->retText);
	    sig->retGen = gen;
	}
	rt = sig->retTp;
	if (rt != NULL && rt->kind == TCLT_PRODUCT) {
	    if (sig->unfold == 1) {
		Tcl_Obj *plain = ScalarProductPlain(rt, res);

		if (plain != NULL) {
		    if (plain != res) {
			Tcl_SetObjResult(interp, plain);
		    }
		    return result;	/* la forme dépliée */
		}
	    } else if ((q = ScalarProductQuick(interp, rt, res)) != NULL) {
		SetRet(interp, sig, q);
		return result;
	    }
	}
    }
    if (TclIsAnnotated(res) && TclAnnotIsSettled(res)) {
	/* déjà du type de retour (return $p, p typée) : rien à faire */
	TclType *rt = TclAnnotTypeOf(interp, sig->retText), *vt = NULL;

	if (rt != NULL && TclAnnotInfo(res, NULL, &vt, NULL, NULL) == 1
		&& vt == rt) {
	    SetRet(interp, sig, res);
	    return result;
	}
    }
    Tcl_IncrRefCount(res);
    if (TclIsAnnotated(res)) {
	if (TclAnnotCheckOldLabel(interp, res) != TCL_OK) {
	    Tcl_Obj *msg = Tcl_GetObjResult(interp);

	    Tcl_IncrRefCount(msg);
	    ResetReturn(interp, result);
	    Tcl_SetObjResult(interp, msg);
	    Tcl_DecrRefCount(msg);
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "OLDLABEL", (char *) NULL);
	    Tcl_DecrRefCount(res);
	    return TCL_ERROR;
	}
	lab = TclAnnotLabelOf(res);
	TclAnnotExpire(interp, res);
    }
    if (lab == NULL) {
	/* le cas courant : une valeur sans étiquette (cast direct) */
	if (TclAnnotCastText(interp, sig->retText, res, &out) == TCL_OK) {
	    SetRet(interp, sig, out);
	    Tcl_DecrRefCount(res);
	    return result;
	}
	pushed = NULL;
	base = NULL;
	goto failed;
    }
    {
	/* {/v} : v doit être une variante du type de retour, une somme */
	TclType *rt = TclAnnotTypeOf(interp, sig->retText);
	Tcl_Size ll;
	const char *lt = Tcl_GetStringFromObj(lab, &ll);
	char *vn = (char *) Tcl_Alloc(ll);

	memcpy(vn, lt + 1, ll - 1);	/* {/v} : le nom suit la barre */
	vn[ll - 1] = '\0';
	if (strchr(vn, '/') != NULL) {
	    *strchr(vn, '/') = '\0';	/* v18b : {/v/w}, la variante v */
	}
	while (rt != NULL && rt->kind != TCLT_SUM && rt->under != NULL) {
	    rt = rt->under;
	}
	if (rt == NULL || rt->kind != TCLT_SUM) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("label {%s} on a return "
		    "value: the return type %s is not a sum", lt,
		    Tcl_GetString(sig->retText)));
	} else if (TclTypeFieldIndex(rt, vn) < 0) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("label {%s} on a return "
		    "value: %s has no variant \"%s\"", lt,
		    Tcl_GetString(sig->retText), vn));
	} else {
	    rt = NULL;			/* bonne étiquette */
	}
	Tcl_Free(vn);
	if (rt != NULL) {
	    Tcl_Obj *msg = Tcl_GetObjResult(interp);

	    Tcl_IncrRefCount(msg);
	    ResetReturn(interp, result);
	    Tcl_SetObjResult(interp, msg);
	    Tcl_DecrRefCount(msg);
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "LABEL", (char *) NULL);
	    pushed = NULL;
	    base = NULL;
	    result = TCL_ERROR;
	    goto cleanup;
	}
    }
    base = TclAnnotPush(res, lab);
    Tcl_IncrRefCount(base);
    pushed = TclAnnotPush(base, sig->retText);
    Tcl_IncrRefCount(pushed);
    rc = TclAnnotSettle(interp, pushed, NULL, 0, &out);
    if (rc == TCL_OK) {
	SetRet(interp, sig, out);
    } else {
	Tcl_Obj *msg;

      failed:
	msg = Tcl_ObjPrintf("return value {%s}: ",
		Tcl_GetString(sig->retText));

	Tcl_AppendObjToObj(msg, Tcl_GetObjResult(interp));
	Tcl_IncrRefCount(msg);
	{
	    Tcl_Obj *code = Tcl_GetReturnOptions(interp, TCL_ERROR), *ec = NULL,
		    *k = Tcl_NewStringObj("-errorcode", -1);

	    Tcl_IncrRefCount(code);
	    Tcl_IncrRefCount(k);
	    Tcl_DictObjGet(NULL, code, k, &ec);
	    if (ec != NULL) {
		Tcl_IncrRefCount(ec);
	    }
	    ResetReturn(interp, result);
	    Tcl_SetObjResult(interp, msg);
	    if (ec != NULL) {
		Tcl_SetObjErrorCode(interp, ec);
		Tcl_DecrRefCount(ec);
	    }
	    Tcl_DecrRefCount(k);
	    Tcl_DecrRefCount(code);
	}
	Tcl_DecrRefCount(msg);
	result = TCL_ERROR;
    }
  cleanup:
    if (pushed != NULL) {
	Tcl_DecrRefCount(pushed);
    }
    if (base != NULL) {
	Tcl_DecrRefCount(base);
    }
    if (lab != NULL) {
	Tcl_DecrRefCount(lab);
    }
    Tcl_DecrRefCount(res);
    return result;
}

/* type proc NOM : la signature (dict : args, return). */
static int
TypeProcCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Proc *procPtr;
    TclTypedSig *sig;
    Tcl_Obj *d;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "procName");
	return TCL_ERROR;
    }
    procPtr = TclFindProc((Interp *) interp, Tcl_GetString(objv[2]));
    if (procPtr == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("\"%s\" isn't a procedure",
		Tcl_GetString(objv[2])));
	Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "PROCEDURE",
		Tcl_GetString(objv[2]), (char *) NULL);
	return TCL_ERROR;
    }
    sig = (TclTypedSig *) procPtr->typedSig;
    d = Tcl_NewDictObj();
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("args", 4),
	    (sig != NULL && sig->argsText != NULL) ? sig->argsText
	    : Tcl_NewObj());
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("return", 6),
	    (sig != NULL && sig->retText != NULL) ? Tcl_ObjPrintf("%s%s",
	    sig->unfold == 2 ? "{**}" : sig->unfold == 1 ? "{*}" : "",
	    Tcl_GetString(sig->retText)) : Tcl_NewObj());
    /* v16z : le produit des valeurs d'un appel (type call) */
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("record", 6),
	    SigRecord(interp, procPtr, 0, NULL));
    Tcl_SetObjResult(interp, d);
    return TCL_OK;
}

/*
 * v16z : type call ?TYPE? -- l'appel courant, comme une valeur (l'appel
 * réifié). Une signature est un produit : les arguments liés d'un appel en
 * sont une valeur.
 *
 *  - Sans TYPE : le produit « enregistrement » de la signature. Chaque champ
 *    y est sous le nom de sa locale (-mode : mode), avec son type ; un champ
 *    variadique {T}nom... y est un list.T, un lien {var.T}n la valeur de la
 *    variable (T). Un champ sans valeur à cet appel (option absente sans
 *    défaut, lien vers une variable qui n'existe pas) n'y est pas. Pour une
 *    procédure classique : {any}a pour chaque argument, {list}args.
 *  - Avec TYPE (un produit) : chaque champ de TYPE prend la variable locale
 *    de même nom ; un champ sans variable prend le défaut de TYPE.
 *
 * SigRecord rend le texte du produit (les champs dans l'ordre de la
 * signature) et, si frame != NULL, les paires nom/valeur de l'appel.
 */

/* La valeur d'une option exclusive : la variante choisie (un littéral), ou
 * « variante charge ». NULL : aucune. */
static Tcl_Obj *
ExclValue(Tcl_Interp *interp, TypedArg *a)
{
    const TclType *sum = a->sub, *vp;
    Tcl_Obj *vn = Tcl_ObjGetVar2(interp, a->local, NULL, 0), *l, *pay;
    Tcl_Size v, d, np = 0;

    if (vn == NULL || sum == NULL) {
	return NULL;
    }
    v = SumVariantByName(sum, Tcl_GetString(vn));
    if (v < 0) {
	return NULL;
    }
    if (sum->fields[v].type == NULL || IsFlagType(sum->fields[v].type)) {
	return vn;
    }
    if ((vp = UnderKind(sum->fields[v].type, TCLT_PRODUCT)) != NULL) {
	/* une variante produit : ses champs sont des locales */
	Tcl_Obj **pairs = (Tcl_Obj **) Tcl_Alloc(
		(2 * vp->nfields + 1) * sizeof(Tcl_Obj *));
	Tcl_Obj *content = NULL;

	for (d = 0; d < vp->nfields; d++) {
	    Tcl_Obj *fv, *ln;

	    if (vp->fields[d].name == NULL) {
		continue;
	    }
	    ln = OptLocalName(vp->fields[d].name);
	    Tcl_IncrRefCount(ln);
	    fv = Tcl_ObjGetVar2(interp, ln, NULL, 0);
	    Tcl_DecrRefCount(ln);
	    if (fv != NULL) {
		pairs[np++] = vp->fields[d].name;
		pairs[np++] = fv;
	    }
	}
	if (TclBuildProductNamed(interp, (TclType *) vp, np, pairs, &content)
		!= TCL_OK) {
	    Tcl_Free(pairs);
	    Tcl_ResetResult(interp);
	    return NULL;
	}
	Tcl_Free(pairs);
	pay = content;
    } else {
	pay = Tcl_ObjGetVar2(interp, VariantName(&sum->fields[v]), NULL, 0);
	if (pay == NULL) {
	    return NULL;
	}
    }
    l = Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, l, vn);
    Tcl_ListObjAppendElement(NULL, l, pay);
    return l;
}

static Tcl_Obj *
SigRecord(Tcl_Interp *interp, Proc *procPtr, int call, Tcl_Obj *pairs)
{
    TclTypedSig *sig = (TclTypedSig *) procPtr->typedSig;
    Tcl_Obj *rec = Tcl_NewObj();
    Tcl_Size i;
    int first = 1;

#define REC_FIELD(T, N) do {						\
	Tcl_AppendPrintfToObj(rec, "%s{%s}%s", first ? "" : "; ", (T),	\
		Tcl_GetString(N));					\
	first = 0;							\
    } while (0)

    if (sig == NULL || sig->n < 0) {
	CompiledLocal *lp = procPtr->firstLocalPtr;
	Tcl_Size k;

	for (k = 0; lp != NULL && k < procPtr->numArgs;
		k++, lp = lp->nextPtr) {
	    Tcl_Obj *nm = Tcl_NewStringObj(lp->name, lp->nameLength), *v;
	    int rest = (k == procPtr->numArgs - 1 && lp->flags & VAR_IS_ARGS);

	    Tcl_IncrRefCount(nm);
	    v = call ? Tcl_ObjGetVar2(interp, nm, NULL, 0) : NULL;
	    if (!call || v != NULL) {
		REC_FIELD(rest ? "list" : "any", nm);
		if (v != NULL) {
		    Tcl_ListObjAppendElement(NULL, pairs, nm);
		    Tcl_ListObjAppendElement(NULL, pairs, v);
		}
	    }
	    Tcl_DecrRefCount(nm);
	}
	return rec;
    }
    for (i = 0; i < sig->n; i++) {
	TypedArg *a = &sig->a[i];
	Tcl_Obj *v = NULL;
	char *tt;

	if (a->isVar) {
	    tt = a->varElem != NULL ? Tcl_GetString(a->varElem) : (char *) "any";
	} else {
	    tt = Tcl_GetString(a->typeText);
	}
	if (call) {
	    v = (a->optKind == OPT_EXCL) ? ExclValue(interp, a)
		    : Tcl_ObjGetVar2(interp, a->local, NULL, 0);
	    if (v == NULL) {
		continue;		/* sans valeur à cet appel */
	    }
	}
	REC_FIELD(tt, a->local);	/* {T}args... : typeText est list.T */
	if (v != NULL) {
	    Tcl_ListObjAppendElement(NULL, pairs, a->local);
	    Tcl_ListObjAppendElement(NULL, pairs, v);
	}
    }
#undef REC_FIELD
    return rec;
}

static int
TypeCallCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Interp *iPtr = (Interp *) interp;
    CallFrame *framePtr = iPtr->varFramePtr;
    Tcl_Obj *pairs, *rec = NULL, *content = NULL, *res, **pv;
    TclType *tp;
    Tcl_Size np, i;
    int rc = TCL_ERROR;

    if (objc > 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "?type?");
	return TCL_ERROR;
    }
    if (framePtr == NULL || !(framePtr->isProcCallFrame & FRAME_IS_PROC)
	    || framePtr->procPtr == NULL) {
	ERR(interp, "CALL", "type call: not called from a procedure");
	return TCL_ERROR;
    }
    pairs = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(pairs);
    if (objc == 3) {
	/* les champs de TYPE, pris dans les locales de même nom */
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(objv[2], &tl);

	tp = TclTypeParse(interp, tt, tl);
	if (tp == NULL) {
	    goto done;
	}
	if (UnderKind(tp, TCLT_PRODUCT) == NULL) {
	    ERR(interp, "CALL", "type call: %s is not a product", tp->name);
	    goto done;
	}
	{
	    const TclType *pp = UnderKind(tp, TCLT_PRODUCT);

	    for (i = 0; i < pp->nfields; i++) {
		Tcl_Obj *v;

		if (pp->fields[i].name == NULL) {
		    continue;
		}
		v = Tcl_ObjGetVar2(interp, pp->fields[i].name, NULL, 0);
		if (v != NULL) {
		    Tcl_ListObjAppendElement(NULL, pairs, pp->fields[i].name);
		    Tcl_ListObjAppendElement(NULL, pairs, v);
		}
	    }
	}
    } else {
	rec = SigRecord(interp, framePtr->procPtr, 1, pairs);
	Tcl_IncrRefCount(rec);
	if (Tcl_GetCharLength(rec) == 0) {
	    /* aucun argument : un produit vide n'existe pas */
	    Tcl_SetObjResult(interp, Tcl_NewObj());
	    rc = TCL_OK;
	    goto done;
	}
	{
	    Tcl_Size rl;
	    const char *rt = Tcl_GetStringFromObj(rec, &rl);

	    tp = TclTypeParse(interp, rt, rl);
	}
	if (tp == NULL) {
	    goto done;
	}
    }
    Tcl_ListObjGetElements(NULL, pairs, &np, &pv);
    if (TclBuildProductNamed(interp, tp, np, pv, &content) != TCL_OK) {
	goto done;
    }
    Tcl_IncrRefCount(content);
    res = TclNewAnnotated(interp, tp, -1, content);
    Tcl_DecrRefCount(content);
    Tcl_SetObjResult(interp, res);
    rc = TCL_OK;

  done:
    Tcl_DecrRefCount(pairs);
    if (rec != NULL) {
	Tcl_DecrRefCount(rec);
    }
    return rc;
}

/* info args / info default d'une procédure typée : les champs. NULL, -1 :
 * liste d'arguments classique. */
Tcl_Obj *
TclTypedSigArgNames(void *sigv)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Obj *l;
    Tcl_Size i;

    if (sig == NULL || sig->n < 0) {
	return NULL;
    }
    l = Tcl_NewListObj(0, NULL);
    for (i = 0; i < sig->n; i++) {
	Tcl_ListObjAppendElement(NULL, l, sig->a[i].name);
    }
    return l;
}

/* 1 : le champ a un défaut (*defPtr, ou le texte [cmd]) ; 0 : non ; -1 : pas
 * un champ ; -2 : liste classique. */
int
TclTypedSigDefault(void *sigv, const char *name, Tcl_Obj **defPtr)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size i;

    if (sig == NULL || sig->n < 0) {
	return -2;
    }
    for (i = 0; i < sig->n; i++) {
	if (strcmp(Tcl_GetString(sig->a[i].name), name) == 0) {
	    if (sig->a[i].defval != NULL) {
		*defPtr = sig->a[i].defval;
		return 1;
	    }
	    if (sig->a[i].defcmd != NULL) {
		*defPtr = Tcl_ObjPrintf("[%s]",
			Tcl_GetString(sig->a[i].defcmd));
		return 1;
	    }
	    if (sig->a[i].isFlag) {
		*defPtr = Tcl_NewWideIntObj(0);	/* un drapeau absent : 0 */
		return 1;
	    }
	    return 0;
	}
    }
    return -1;
}

/* v16s : les noms des variables locales des champs (pour qu'elles soient
 * des locales compilées : tclProc.c, AddTypedLocals). */
Tcl_Size
TclTypedSigLocals(void *sigv, Tcl_Obj ***namesPtr)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size i;

    if (sig == NULL || sig->n <= 0) {
	*namesPtr = NULL;
	return 0;
    }
    if (sig->locals == NULL) {
	sig->locals = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * sig->n);
	for (i = 0; i < sig->n; i++) {
	    sig->locals[i] = sig->a[i].local;
	}
    }
    *namesPtr = sig->locals;
    return sig->n;
}

/* v16s : la signature lie elle-même les mots (liste typée) : InitArgsAndLocals
 * n'a pas à faire la liste « args ». */
int
TclTypedSigTakesWords(void *sigv)
{
    return sigv != NULL && ((TclTypedSig *) sigv)->n >= 0;
}
