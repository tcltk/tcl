/*
 * tclTypeCompile.c --
 *
 *	« is », « declare » et les déclarations compilées ; l'affectation par
 *	tuples et le contenu d'une valeur annotée dans expr. TIP « Types ».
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
int
TclTypeIsValueTest(Tcl_Interp *interp, Tcl_Obj *typeObj, Tcl_Obj *valueObj,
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
	    result = (vt == want || TclTypesTypeIncludes(want, vt, 0));
	}
    } else {
	content = TCL_ANNOT_CONTENT(valueObj);
	result = (TclTypeValidate(NULL, want, content, -1, &dv) == TCL_OK);
    }
    *resultPtr = result;
    return TCL_OK;
}

int
TclTypeIsValueObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    int result = 0;
    (void) clientData;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 1, objv, "value type");
	return TCL_ERROR;
    }
    if (TclTypeIsValueTest(interp, objv[2], objv[1], &result) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_ResetResult(interp);
    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(result));
    return TCL_OK;
}

int
TclTypeIsOpObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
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
    if (want->variantOf != NULL) {
	/*
	 * 17 décembre : le cas courant, x is S/v sur une variable qui tient
	 * une valeur typée de S (la fin d'une liste chaînée : c is
	 * linkCell/fin) : la variable lue directement, sans nom canonique.
	 * Tout autre cas suit le chemin général ci-dessous.
	 */
	Tcl_Obj *fv = Tcl_ObjGetVar2(interp, objv[1], NULL, 0);
	TclType *vt = NULL;
	int vv = -1;

	if (fv != NULL && TclAnnotInfo(fv, &content, &vt, &vv, NULL) == 1
		&& vt != NULL && (vt->variantOf != NULL ? vt->variantOf : vt)
			== want->variantOf) {
	    TclType *root = want->variantOf;
	    int vi = (int) want->variantIdx;

	    result = (vv == vi && (vt == want
		    || want->fields[vi].type == root->fields[vi].type
		    || TclTypeValidate(NULL, want, content, vi, NULL)
		    == TCL_OK));
	    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(result));
	    return TCL_OK;
	}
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
	    if (exists) {
		canon = cn;		/* 17 déc. : gardé, pas recalculé */
	    } else {
		Tcl_DecrRefCount(cn);
	    }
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

	if (canon == NULL
		&& TclVarRefCanon(interp, objv[1], &canon) == TCL_OK) {
	    Tcl_IncrRefCount(canon);
	}
	if (canon != NULL) {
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
    if (canon == NULL) {
	if (TclVarRefCanon(interp, objv[1], &canon) != TCL_OK) {
	    Tcl_ResetResult(interp);
	    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(0));
	    return TCL_OK;
	}
	Tcl_IncrRefCount(canon);
    }
    have = TclVarRefType(interp, Tcl_GetString(canon));
    if (have != NULL) {
	/* v18k : la même inclusion que type is : un mm n'est pas un kg,
	 * même tous deux d'int (TclTypeIncludes ne voyait que la structure) */
	result = (have == want || TclTypesTypeIncludes(want, have, 0));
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
	 * v16s : double et int simples vérifiés directement (TclTypeValidateG fait
	 * la même chose après ses cas généraux) ; le message vient de
	 * TclTypeValidate. */
	double dv;
	int quick = (tp->binLink == NULL && tp->pred == NULL)
		&& (tp->kind == TCLT_DOUBLE
		? Tcl_GetDoubleFromObj(NULL, valueObj, &dv) == TCL_OK
		: (tp->bitWidth == 0 && tp->binKind != TCLBIN_UINT
		    && tp->binKind != TCLBIN_SINT
		    && TclTypeIsIntegerValue(valueObj)));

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

int
TclTypeDeclareObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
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
int
TclTypeContentObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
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
