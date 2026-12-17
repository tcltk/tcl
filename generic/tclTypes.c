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

/* Le nom d'une famille déclarée (type def nom(params) …) ? Pour les têtes
 * qualifiées : elf(zz) reste un texte de type (erroné), pas une tête. */
int
TclTypeIsFamilyName(Tcl_Interp *interp, const char *w, Tcl_Size len)
{
    TypeData *d = TclTypeGetData(interp);

    return d != NULL && TclTypesFindGeneric(interp, d, w, len) != NULL;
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

char *
TclTypeDupStr(const char *s, Tcl_Size len)
{
    char *r = (char *) Tcl_Alloc(len + 1);

    memcpy(r, s, len);
    r[len] = '\0';
    return r;
}

TclType *
TclTypeNewType(TypeData *d, TclTypeKind kind, const char *name)
{
    TclType *tp = (TclType *) Tcl_Alloc(sizeof(TclType));

    memset(tp, 0, sizeof(TclType));
    tp->kind = kind;
    tp->name = TclTypeDupStr(name, (Tcl_Size) strlen(name));
    tp->owner = d;
    if (d->nAll == d->capAll) {
	d->capAll = d->capAll ? 2 * d->capAll : 32;
	d->all = (TclType **) Tcl_Realloc(d->all,
		d->capAll * sizeof(TclType *));
    }
    d->all[d->nAll++] = tp;
    return tp;
}

static TclType *
Builtin(TypeData *d, TclTypeKind kind, const char *name)
{
    int isNew;
    TclType *tp = TclTypeNewType(d, kind, name);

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
	tp = TclTypeNewType(d, kind, Tcl_DStringValue(ds));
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
	tp = TclTypeNewType(d, elem->kind, Tcl_DStringValue(&ds));
	tp->nominal = elem->nominal;
	TclTypeCopyInto(tp, elem);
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
	tp = TclTypeNewType(d, elem->kind, Tcl_DStringValue(&ds));
	tp->nominal = elem->nominal;
	TclTypeCopyInto(tp, elem);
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
		rt = TclTypeNewType(d, TCLT_INT, Tcl_DStringValue(&rs));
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

int
TclTypeLiteralFits(Tcl_Obj *literal, const TclType *tp)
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

int
TclTypeIncludesD(const TclType *a, const TclType *b, int depth)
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
		if (!TclTypeVariantIncludes(&a->fields[i], &b->fields[i])
			&& a->fields[i].type != b->fields[i].type) {
		    return 0;
		}
		continue;
	    }
	    if (!TclTypeVariantIncludesType(&a->fields[i], b, depth)) {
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
		    && TclTypeIncludesD(a, b->fields[i].type, depth + 1)) {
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
	    return TclTypeIncludesD(a->elem, b->elem, depth + 1)
		    && ArityWithin(a->lenRange ? a->lenMin : a->arity < 0 ? 0
			    : a->arity, a->lenRange ? a->lenMax : a->arity, b);
	case TCLT_INT:
	case TCLT_DOUBLE:
	    /* un scalaire est une liste d'un élément */
	    return TclTypeIncludesD(a, b->elem, depth + 1) && ArityWithin(1, 1, b);
	case TCLT_DICT: {
	    /* un dictionnaire est une liste de 2n éléments */
	    Tcl_Size req = 0;

	    for (i = 0; i < a->nkeys; i++) {
		req += a->keys[i].optional ? 0 : 1;
	    }
	    return TclTypeIncludesD(a->key, b->elem, depth + 1)
		    && TclTypeIncludesD(a->elem, b->elem, depth + 1)
		    && ArityWithin(2 * req, a->keyed ? 2 * a->nkeys : -1, b);
	}
	case TCLT_PRODUCT:
	    for (i = 0; i < a->nfields; i++) {
		if (!TclTypeIncludesD(a->fields[i].type, b->elem, depth + 1)) {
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
		&& TclTypeIncludesD(a->elem, b->elem, depth + 1) && KeysWithin(a, b);
    case TCLT_PRODUCT:
	if (a->kind != TCLT_PRODUCT || a->nfields != b->nfields) {
	    return 0;
	}
	for (i = 0; i < a->nfields; i++) {
	    if (strcmp(Tcl_GetString(a->fields[i].name),
		    Tcl_GetString(b->fields[i].name)) != 0
		    || !TclTypeIncludesD(a->fields[i].type, b->fields[i].type,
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
    return TclTypeIncludesD(a, b, 0);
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

int
TclTypeIsIntegerValue(Tcl_Obj *v)
{
    void *clientData;
    int type;

    if (Tcl_GetNumberFromObj(NULL, v, &clientData, &type) != TCL_OK) {
	return 0;
    }
    return type == TCL_NUMBER_INT || type == TCL_NUMBER_BIG;
}

/*
 * Valide la valeur "value" (contenu, jamais une valeur annotée) contre tp.
 * Somme : variantHint >= 0 impose la variante ; sinon la première variante
 * qui accepte est retenue, et c'est une erreur si une variante suivante
 * qui accepte aussi n'inclut pas la première (balise nécessaire).
 */
int
TclTypeValidate(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value,
	int variantHint, int *variantOut)
{
    return TclTypeValidateG(interp, tp, value, variantHint, variantOut, NULL);
}

int
TclTypeValidateG(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value,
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
    {
	/*
	 * 17 décembre : une valeur déjà certifiée de ce type (le même type
	 * interné) n'est pas revérifiée : sa validation a eu lieu quand elle
	 * l'a reçu. Sans ce raccourci, une valeur récursive (une liste
	 * chaînée faite cellule par cellule) revérifiait toute sa queue à
	 * chaque cellule.
	 */
	TclType *ownTp = NULL;
	int ownVariant = -1;

	if (TclAnnotCertified(value, &ownTp, &ownVariant) && ownTp == tp
		&& (variantHint < 0 || tp->kind != TCLT_SUM
			|| variantHint == ownVariant)) {
	    if (variantOut != NULL) {
		*variantOut = tp->kind == TCLT_SUM ? ownVariant : -1;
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
	if (TclTypeValidateG(interp, tp->predBase, value, variantHint, variantOut,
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
	    Tcl_Size la, lb;
	    const char *sa, *sb;

	    if (g->tp != tp) {
		continue;
	    }
	    if (g->value != value) {
		/* 17 décembre : la longueur d'abord (une queue est plus
		 * courte que sa cellule : rien à comparer) */
		sa = Tcl_GetStringFromObj(g->value, &la);
		sb = Tcl_GetStringFromObj(value, &lb);
		if (la != lb || memcmp(sa, sb, la) != 0) {
		    continue;
		}
	    }
	    {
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
	if (!TclTypeIsIntegerValue(value)) {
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
		if (TclTypeValidateG(interp, tp->elem, elems[i], -1, NULL, &me)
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
	    if (TclTypeValidateG(interp, tp->elem, v, -1, NULL, &me) != TCL_OK) {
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
	    if (TclTypeValidateG(interp, tp->fields[i].type, elems[i],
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
		TclTypeSumFormError(interp, tp, value);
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
		if (TclTypeValidateG(interp, tp->fields[vi].type, pl, -1, NULL, &me)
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
		    || !TclTypeVariantAccepts(&tp->fields[variantHint], value, &me)) {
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
		&& TclTypeCanonDisjoint(tp->fields[0].type, tp->fields[1].type)) {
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
			&& !TclTypeVariantAccepts(&tp->fields[pick], value, &me)) {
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
		if (TclTypeVariantAccepts(&tp->fields[i], value, &me)) {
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
			    && TclTypeVariantIncludes(&tp->fields[acc[b]],
				    &tp->fields[acc[a]])
			    && !TclTypeVariantIncludes(&tp->fields[acc[a]],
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
	if (first < 0 && tp->nfields == 1 && tp->fields[0].type == NULL
		&& tp->fields[0].literal != NULL) {
	    /* 13 décembre : un type constant {"n"} */
	    if (strncmp(tp->name, "sum<", 4) == 0) {
		ERR(interp, "SUM", "value \"%s\" is not \"%s\" (a constant)",
			Tcl_GetString(value),
			Tcl_GetString(tp->fields[0].literal));
	    } else {
		ERR(interp, "SUM", "value \"%s\" is not \"%s\" (the constant "
			"type %s)", Tcl_GetString(value),
			Tcl_GetString(tp->fields[0].literal), tp->name);
	    }
	    return TCL_ERROR;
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

int
TclTypeInhabited(const TclType *tp, const TclType **stack, int depth)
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
	    if (!TclTypeInhabited(tp->fields[i].type, stack, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    case TCLT_SUM:
	stack[depth] = tp;
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type == NULL
		    || TclTypeInhabited(tp->fields[i].type, stack, depth + 1)) {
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
    char *name = TclTypeDupStr(w, len);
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

int
TclTypeDuplicateName(const TclTypeField *fields, Tcl_Size n)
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
		|| text[k] == '.' || (text[k] & 0x80)); k++) {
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

/*
 * v17z : type include U T : toute valeur de T entre dans U sans cast, sans
 * vérification qui puisse échouer, et reste égale à elle-même (au sens de
 * ==). Voir doc/CONCEPTION-sommes-num.md, section 4.
 */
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

/*
 * v16o : la définition d'un type, dans la syntaxe de type def (ce que
 * « type def NOM » rend). Un type nommé s'écrit par son nom, sauf au premier
 * niveau ; un produit ou une somme anonymes s'écrivent en entier.
 */
/* type is {question?}SUJET : une question sur un type ou une valeur. */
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
 * "z is T = valeur" dans expr : ::tcl::unsupported::declare nom type valeur
 * déclare la variable NOM de type TYPE (comme set {T}nom valeur) et lui
 * affecte VALEUR (validée). Le résultat est la valeur typée.
 */

/* La valeur typée d'une déclaration X is T = v : *typedPtr, sans
 * référence propre (la valeur elle-même quand elle est déjà de type T).
 * mayOwn : valueObj non partagée peut devenir le contenu (valeur de la pile
 * d'exécution, que seule la pile tient : la liste neuve de (a, b)). */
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
    TclType *anyT;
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
    anyT = Builtin(d, TCLT_STRING, "any");
    anyT->metaMask = TCL_META_ANY;
    Builtin(d, TCLT_STRING, "bare")->metaMask = TCL_META_BARE;	/* v17e */
    Builtin(d, TCLT_STRING, "typed")->metaMask = TCL_META_TYPED;
    Builtin(d, TCLT_STRING, "noted")->metaMask = TCL_META_NOTED;
    Builtin(d, TCLT_STRING, "typednoted")->metaMask = TCL_META_TYPED_NOTED;
    Builtin(d, TCLT_INT, "flag");		/* v16q : option sans valeur, 0/1 */
    d->tList = Builtin(d, TCLT_LIST, "list");
    d->tList->arity = -1;			/* liste extensible */
    d->tList->elem = anyT;		/* 6 décembre : {list} reçoit des
					 * éléments typés ou annotés */
    d->tDict = Builtin(d, TCLT_DICT, "dict");
    d->tDict->key = d->tDict->elem = d->tString;
    d->tVar = Builtin(d, TCLT_VAR, "var");
    d->tVar->elem = d->tString;
    /* at(EXPR).T : constructeur sans nom de type (voir tclTypeParse.c) */
    d->tAt = TclTypeNewType(d, TCLT_LIST, "at");
    /* *(...).T : idem */
    d->tLink = TclTypeNewType(d, TCLT_LIST, "*");
    /* "array" est réservé sans sémantique : entrée à valeur NULL. */
    Tcl_SetHashValue(Tcl_CreateHashEntry(&d->names, "array", &isNew), NULL);
    Tcl_SetAssocData(interp, "tclTypes", DeleteData, d);
    ((Interp *) interp)->typesData = d;
    d->interp = interp;
    d->opsGen = 1;
    Tcl_SetAssocData(interp, "tclTypesOps", NULL, (void *) &tclTypeTypesOpsApi);
    {
	int k;

	for (k = 0; k < tclBuiltinTypeSpecCount; k++) {
	    TclTypesRegisterOps(interp, &tclBuiltinTypeSpecs[k]);
	}
    }
    Tcl_CreateObjCommand2(interp, "type", TclTypeObjCmd, d, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::mathop::is", TclTypeIsOpObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::isvalue",
	    TclTypeIsValueObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::content", TclTypeContentObjCmd,
	    NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::declare", TclTypeDeclareObjCmd,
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
    Tcl_CreateObjCommand2(interp, "::tcl::verb::call", TclVerbCallObjCmd,
	    NULL, NULL);		/* 13 déc. : le contrat d'un verbe */
    Tcl_CreateObjCommand2(interp, "::tcl::expr::tree", TclExprTreeObjCmd,
	    NULL, NULL);		/* 13 déc. : le type expr */
    Tcl_CreateObjCommand2(interp, "::tcl::expr::source", TclExprSourceObjCmd,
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
	/* 7 décembre : le script structuré, une liste de commandes */
	/* 13 décembre : l'expression en arbre étiqueté (tclTypeExprTree.c) ;
	 * le premier champ (kind) est un littéral qui rend la somme disjointe */
	(void) Tcl_EvalEx(interp,
		"::type def ::words {list}; "
		"::type def {::verb({string}sig = {}, {string}ret = {})} "
		"{{list}proc, {list}native, {list}alias, "
		"{list}ensemble, {list}coroutine, {list}object, {list}import, "
		"{list}lambda, {list}unresolved}; "
		"::type def ::expr {"
		"{{\"n\"}kind; {expr}left; {string}op; {expr}right}n"
		" | {{\"pre\"}kind; {string}op; {expr}right}pre"
		" | {{\"call\"}kind; {string}fn; {list.expr}args}call"
		" | {{\"tuple\"}kind; {list.expr}items}tuple"
		" | {{\"seq\"}kind; {list.expr}items}seq"
		" | {{\"var\"}kind; {string}name}var"
		" | {{\"word\"}kind; {string}text}word"
		" | {{\"lit\"}kind; {string}text}lit"
		" | {{\"str\"}kind; {string}text}str"
		" | {{\"cmd\"}kind; {words}script}cmd"
		" | {{\"sub\"}kind; {expr}expr}sub}; "
		"::type convert string expr {{{string}s} {::tcl::expr::tree $s}}",
		-1, TCL_EVAL_GLOBAL);
	(void) Tcl_EvalEx(interp, "::type def ::command "
		"{{list}l, {string}s, {expr}e, {words}words}; "
		"::type def ::script {list.command}", -1, TCL_EVAL_GLOBAL);
	Tcl_RestoreInterpState(interp, st);
	hPtr = Tcl_FindHashEntry(&d->names, "::num");
	if (hPtr == NULL) {
	    hPtr = Tcl_FindHashEntry(&d->names, "num");
	}
	if (hPtr != NULL && Tcl_GetHashValue(hPtr) != NULL) {
	    ((TclType *) Tcl_GetHashValue(hPtr))->reserved = 1;
	}
	{
	    static const char *const sn[] = {"::command", "::script", "::expr",
		    "::words", "::verb"};
	    static const int sr[] = {1, TCLT_RESERVED_SCRIPT, TCLT_RESERVED_EXPR,
		    TCLT_RESERVED_WORDS, TCLT_RESERVED_VERB};
	    int k;

	    for (k = 0; k < 5; k++) {
		hPtr = Tcl_FindHashEntry(&d->names, sn[k]);
		if (hPtr == NULL) {
		    hPtr = Tcl_FindHashEntry(&d->names, sn[k] + 2);
		}
		if (hPtr != NULL && Tcl_GetHashValue(hPtr) != NULL) {
		    ((TclType *) Tcl_GetHashValue(hPtr))->reserved = sr[k];
		}
	    }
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
