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
#include "tclTypesLocal.h"

TypeData *
TclTypeGetData(Tcl_Interp *interp)
{
    /* gardé dans l'interpréteur (Interp.typesData), posé par TclTypesInit */
    return (TypeData *) ((Interp *) interp)->typesData;
}

/* (uid, gen) de la table de types de l'interpréteur : 0 si aucune. */
int
TclTypesGeneration(Tcl_Interp *interp, size_t *uidPtr, size_t *genPtr)
{
    TypeData *d = TclTypeGetData(interp);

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
    TypeData *d = TclTypeGetData(interp);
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
void
TclTypeLambdasFlush(TypeData *d)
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
    TclTypeLambdasFlush(d);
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
	TclTypePredProgFree(d->all[i]);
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
    TclTypeLambdasFlush(d);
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
const char *
TclTypeMemberName(const TclType *tp, Tcl_Size i)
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
    TclTypeAppendMemberName(&name, TclTypeMemberName(sum, idx));
    if (payload != NULL) {
	/* la charge restreinte : son chemin de membres (temp/fahrenheit sous
	 * mesure/some : /fahrenheit) */
	const TclType *p = payload;

	while (p != NULL && p->variantOf != NULL) {
	    Tcl_DStringAppend(&name, "/", 1);
	    TclTypeAppendMemberName(&name, TclTypeMemberName(p->variantOf,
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
			TclTypeMemberName(b->variantOf, b->variantIdx),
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
	elem->listOf = TclTypesMakeList(TclTypeGetData(interp), elem);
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
    return TclTypeGetData(interp)->tString;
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

static int ValidateG(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value,
	int variantHint, int *variantOut, const ValGuard *up);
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
	return TclTypePredCheck(interp, tp, value);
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
			? TclTypeMemberName(tp, variantHint) : "?", tp->name);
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
    env.d = TclTypeGetData(interp);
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

Tcl_Obj *
TclTypeFindRule(TypeData *d, const char *from, const char *to)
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
    TypeData *d = TclTypeGetData(interp);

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
    d = TclTypeGetData(interp);
    if (d->converts.numEntries == 0) {
	return 0;
    }
    return (tp->nominal && tp->under != NULL
	    && TclTypeFindRule(d, tp->under->name, tp->name) != NULL)
	    || TclTypeFindRule(d, "any", tp->name) != NULL
	    || TclTypeFindRule(d, "string", tp->name) != NULL;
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
    d = TclTypeGetData(interp);
    if (tp->nominal && tp->under != NULL
	    && (rule = TclTypeFindRule(d, tp->under->name, tp->name)) != NULL) {
	/* la validation du nominal */
	if (TclTypeComplete(interp, tp->under, content, -1, NULL) != TCL_OK
		|| ApplyBareRule(interp, tp, rule, content) != TCL_OK) {
	    return TCL_ERROR;
	}
	return TclTypeComplete(interp, tp, content, variantHint, variantOut);
    }
    rule = TclTypeFindRule(d, "any", tp->name);
    if (rule == NULL) {
	rule = TclTypeFindRule(d, "string", tp->name);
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
    TypeData *d = TclTypeGetData(interp);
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
		    TclTypeMemberName(root, variant), target->name);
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
Tcl_Size
TclTypeSumLiteralIndex(const TclType *tp, Tcl_Obj *name)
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
    TypeData *d = TclTypeGetData(interp);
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
    TypeData *d = TclTypeGetData(interp);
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
    fn = TclTypeMemberName(sum, from);		/* v18b : un littéral aussi */
    tn = TclTypeMemberName(sum, to);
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

    return DerefTypeG(interp, TclTypeGetData(interp), tp, stack, 0);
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
 * TclTypeBinRepr --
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

/*
 * TclTypeLinkRepr --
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

int
TclTypeLinkRepr(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    TypeData *d = TclTypeGetData(interp);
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

    if (TclTypeBinRepr(interp, lk->repr, depth + 1, vis, &reprR) != TCL_OK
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
	if (TclTypeBinRepr(interp, some, depth + 1, vis, &targR) != TCL_OK) {
	    Tcl_DecrRefCount(reprR);
	    return TCL_ERROR;
	}
    } else {
	/* la cible, avec sa propre décoration (un lien, at...) */

	Tcl_Obj *vis2 = vis;

	if (target->binLink != NULL || target->binAt != NULL
		|| target->binTag != NULL) {
	    if (TclTypeBinRepr(interp, target, depth + 1, vis2, &targR) != TCL_OK) {
		Tcl_DecrRefCount(reprR);
		return TCL_ERROR;
	    }
	} else if (TclTypeBinReprBody(interp, target, depth + 1, vis2, &targR)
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

int
TclTypeCheckRefs(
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

Tcl_Size
TclTypeLocalWords(Tcl_Obj *word, Tcl_Obj **words, Tcl_Obj **subject, TclObjVec *keep)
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
    TclTypeDefText(f->type, 2, ds);		/* les accolades du champ suffisent */
    Tcl_DStringAppend(ds, "}", 1);
    if (f->name != NULL) {
	Tcl_DStringAppend(ds, Tcl_GetString(f->name), -1);
    }
    DefDefault(f, ds);
}

void
TclTypeDefText(const TclType *tp, int top, Tcl_DString *ds)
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
	TclTypeAppendMemberName(ds, TclTypeMemberName(tp, tp->variantIdx));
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
	    TclTypeDefText(tp->under, 0, ds);	/* type def mm double */
	} else {
	    Tcl_DStringAppend(ds, tp->name, -1);
	}
	return;
    case TCLT_VAR:
	Tcl_DStringAppend(ds, tp->varTyped ? "var(typed)" : "var", -1);
	if (tp->elem != NULL) {
	    Tcl_DStringAppend(ds, ".", 1);
	    TclTypeDefText(tp->elem, 0, ds);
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
	    TclTypeDefText(tp->elem, 0, ds);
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
	    TclTypeDefText(tp->elem, 0, ds);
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
	    TclTypeDefText(tp->fields[tp->variantIdx].type, 1, &ds);
	}
	Tcl_DStringResult(interp, &ds);
	return TCL_OK;
    }
    TclTypeDefText(tp, 1, &ds);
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
    n = TclTypeLocalWords(objv[2], &words, &subject, &keep);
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
/* « not vectorizable near "…" » : là où la lecture s'est arrêtée */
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

int
TclTypeObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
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
	int urc = TclTypeCastWordUnfold(interp, objv[1]);	/* v16r : {*}T, {**}T */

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
	    return TclTypeDefForms(interp, d, objc, objv);	/* 24/11 */
	}
	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, isAlias ? "name definition"
		    : "name ?definition?");
	    return TCL_ERROR;
	}
	/* type def {-compact}T ... : options sur le nom du type */
	TclTypeLocalWords(objv[2], &words, &nameObj, &keep);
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

	nw = TclTypeLocalWords(objv[1], &words, &verb, &keep);
	Tcl_IncrRefCount(words);
	if (nw != 1) {
	    ERR(interp, "EXPORT", "type export needs one target: "
		    "type {c!}export T ?T ...?");
	} else {
	    const char *t;

	    Tcl_ListObjIndex(NULL, words, 0, &tg);
	    t = Tcl_GetString(tg);
	    if (strcmp(t, "c!") == 0) {
		rc = TclTypeCCmd(interp, objc, objv);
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
	return TclTypeMetaCmd(interp, objc, objv);	/* v17e */
    }
    if (strcmp(sub, "canonic") == 0) {
	return TclTypeCanonicCmd(interp, objc, objv);	/* v17c */
    }
    if (strcmp(sub, "parse") == 0) {
	return TclTypeParseCmd(interp, objc, objv);	/* v17c */
    }
    if (strcmp(sub, "proc") == 0) {
	return TclTypeProcCmd(interp, objc, objv);	/* v16p */
    }
    if (strcmp(sub, "call") == 0) {
	return TclTypeCallCmd(interp, objc, objv);	/* v16z */
    }
    if (strcmp(sub, "binary") == 0) {
	return TclTypeBinaryCmd(interp, objc, objv);
    }
    if (strcmp(sub, "debug") == 0) {
	return TclTypeDebugCmd(interp, objc, objv);	/* v16y */
    }
    if (strcmp(sub, "map") == 0) {
	return TclTypeMapUser(interp, objc, objv);	/* 23/11, v17y */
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
			(k >= 0 || TclTypeSumLiteralIndex(tp, objv[4]) >= 0)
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

	    if (k < 0 && (k = TclTypeSumLiteralIndex(tp, objv[3])) >= 0) {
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
			(k >= 0 || TclTypeSumLiteralIndex(tp, objv[3]) >= 0)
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
Tcl_Obj *
TclTypeScalarProductPlain(TclType *tp, Tcl_Obj *valueObj)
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

Tcl_Obj *
TclTypeScalarProductQuick(Tcl_Interp *interp, TclType *tp, Tcl_Obj *valueObj)
{
    Tcl_Obj *plain = TclTypeScalarProductPlain(tp, valueObj), *copy;

    if (plain == NULL) {
	return NULL;
    }
    copy = (plain == valueObj) ? Tcl_DuplicateObj(valueObj) : plain;
    return TclNewAnnotatedOwn(copy, TclTypeRefFor(interp, tp, -1));
}

int
TclTypeDeclareTyped(Tcl_Interp *interp, Tcl_Obj *typeObj, Tcl_Obj *valueObj,
	int mayOwn, Tcl_Obj **typedPtr)
{
    return TclTypeDeclareTypedTp(interp, TclAnnotTypeOf(interp, typeObj), typeObj,
	    valueObj, mayOwn, typedPtr);
}

/* v16s : la même chose, le type déjà résolu (tp, peut être NULL). */
int
TclTypeDeclareTypedTp(Tcl_Interp *interp, TclType *tp, Tcl_Obj *typeObj,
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
		&& TclTypeFindRule(TclTypeGetData(interp), tp->under->name, tp->name))) {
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
	    && (*typedPtr = TclTypeScalarProductQuick(interp, tp, valueObj)) != NULL) {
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
    if (TclTypeDeclareTyped(interp, objv[2], objv[3], 0, &typed) != TCL_OK) {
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

    if (TclTypeDeclareTyped(interp, typeObj, valueObj, 1, &typed) != TCL_OK) {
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
Tcl_Obj *
TclTypeDeepContent(Tcl_Obj *obj)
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
	    first = TclTypeDeepContent(elv[i]);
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
	    Tcl_ListObjAppendElement(NULL, res, TclTypeDeepContent(elv[j]));
	}
    }
    return res;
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
    Tcl_SetObjResult(interp, TclTypeDeepContent(objv[1]));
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
    Tcl_Obj *content = TclTypeDeepContent(value), **pv;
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
    Tcl_CreateObjCommand2(interp, "type", TclTypeObjCmd, d, NULL);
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
	    TclTypeMapReportObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::annotlost",
	    TclAnnotLostObjCmd, NULL, NULL);	/* v18k */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::exprprofile",
	    TclExprProfileObjCmd, NULL, NULL);	/* v18l */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::scriptprofile",
	    TclTypeScriptProfileObjCmd, NULL, NULL);	/* v18l */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::pathprofile",
	    TclPathProfileObjCmd, NULL, NULL);	/* v18m */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::storage",
	    TclTypeStorageObjCmd, NULL, NULL);	/* v18m */
    Tcl_CreateObjCommand2(interp, "::tcl::expr::parse", TclTypeExprParseObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::expr::format", TclTypeExprFormatObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::expr::literal", TclTypeExprLiteralObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::straight",
	    TclTypeStraightObjCmd, NULL, NULL);	/* v18m */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::vecfor",
	    TclTypeVecForObjCmd, NULL, NULL);	/* v18m */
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
	    TclTypeVecLoopObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::veclast",
	    TclTypeVecLastObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::abi", TclTypeAbiObjCmd,
	    NULL, NULL);
    TclCompactInit(interp);
    Tcl_CreateObjCommand2(interp, "::tcl::mathfunc::popcount", TclTypePopcountCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::mathfunc::bitlen", TclTypeBitlenCmd,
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
