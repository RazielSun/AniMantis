# AniMantis XML v1

The compiler contract. Elements, attributes, booleans and source names are exact-case.

## Root

`<animantis version="1">`: the root is exactly `animantis`, with exact `version="1"` (`InvalidVersion`, `MissingAttribute`).
Sections appear at most once (`DuplicateSection`); `graph` is required (`MissingGraph`).

## Sections

`inputs`, `resources`, `graph`. Anything else is `UnknownElement`; a known element in the wrong parent is `MisplacedElement`.
PI, DOCTYPE, CDATA, non-whitespace text, duplicate attributes, invalid UTF-8 and malformed XML fail.

## Inputs

`<inputs>` has no attributes and holds only `<float>`.

| Attribute | Rule |
|---|---|
| `id` | required; unique among inputs |
| `source` | required: `pawn.ground_speed`, `pawn.velocity_yaw` or `host` (`InvalidSource`) |
| `default` | `host` only (`UnknownAttribute` otherwise); finite float, default 0 |
| `range_in`, `range_out` | together (`InvalidRemap`); each two finite floats separated by whitespace; equal `range_in` endpoints are `InvalidRemap`; reversed ranges are legal |

Gather clamps to the input range and maps linearly to the output range.

## Resources

`<resources>` has no attributes and holds `<sequence>` and `<blendspace>`, each with required unique `id` and
`path` (a non-empty object path parsed to `FSoftObjectPath`; never loaded by the compiler).

## Graph nodes

`<graph output="Id">` requires `output` (`MissingOutput`): exactly one id (`MultipleOutputs` on whitespace or comma,
`UnresolvedReference` when unknown). Children:

| Node | Attributes |
|---|---|
| `sequence` | `id`, `asset`, optional `loop`, `play_rate` |
| `blendspace` | `id`, `asset`, `x`, `y`, optional `loop`, `play_rate` |
| `blend2` | `id`, `a`, `b`, `alpha` |

`asset` names a declared resource of the matching kind (`UnresolvedReference`, `ResourceKindMismatch`); `a` and `b`
name nodes. Every node is reachable from the output exactly once: a node referenced twice is `FanOut`, an output
that is referenced or a loop is `Cycle`, a node not reached is `Unreachable`. Result node order is the authored
order; swapping `a` and `b` swaps only `ChildA`/`ChildB`.

## Bindings

`x`, `y`, `alpha`, `play_rate` take a finite decimal literal (`[+-]digits[.digits][e[+-]digits]`, whole string) or a
declared input id. A resource or node id is `InputKindMismatch`, an unknown id `UnresolvedReference`, a number-like
malformed value (`NaN`, `inf`, `1.5abc`) `InvalidNumber`. `loop` is exactly `true` or `false` (`InvalidBool`).
Ids compare through `FName`, so ids differing only in case collide (`DuplicateId`).

## Source paths

Project-relative, forward slashes, lowercase `.xml`. Empty `PathEmpty`; absolute, drive letter or leading slash
`PathAbsolute`; any `..` segment `PathTraversal`; other extension `PathExtension`; a result outside the project
directory `PathOutsideProject` (defensive; unreachable after the earlier checks). The byte limit is checked from the
file size before reading (`LimitBytes`, `FileReadFailed`).

## Limits

| Limit | Default | Code |
|---|---|---|
| bytes | 262144 | `LimitBytes` |
| elements | 1024 | `LimitElements` |
| depth | 8 | `LimitDepth` |
| attributes per element | 16 | `LimitAttributes` |
| inputs / resources / nodes | 256 / 128 / 128 | `LimitInputs` / `LimitResources` / `LimitNodes` |
| id length | 64 | `LimitIdLength` |
| diagnostics | 32 | `LimitDiagnostics` (last entry of a truncated list) |

Count limits stop compilation; a limit result never returns a definition.

## Diagnostic codes

Compiler codes with the row that proves them (`AniMantis.Compiler.*`, specs under `Source/AniMantisTests/Specs/Compiler/`).
Codes 600-706 belong to later steps.

| Code | Name | Test |
|---|---|---|
| 100 | XmlMalformed | Diagnostics.MalformedXml |
| 101 | XmlForbiddenConstruct | Diagnostics.ProcessingInstructionIsForbidden, DoctypeIsForbidden, CdataIsForbidden |
| 102 | XmlInvalidUtf8 | Diagnostics.InvalidUtf8Byte |
| 103 | XmlDuplicateAttribute | Diagnostics.DuplicateAttribute |
| 104 | XmlText | Diagnostics.TextIsRejected |
| 200 | UnknownElement | Diagnostics.UnknownElement |
| 201 | UnknownAttribute | Diagnostics.UnknownAttribute, AttributeNamesAreCaseSensitive, DefaultOnlyOnHostInputs |
| 202 | MisplacedElement | Diagnostics.MisplacedElement |
| 203 | MissingAttribute | Diagnostics.MissingAttribute, MissingVersion |
| 204 | InvalidVersion | Diagnostics.InvalidVersion |
| 205 | DuplicateSection | Diagnostics.DuplicateSection |
| 206 | MissingGraph | Diagnostics.MissingGraph |
| 207 | EmptyId | Diagnostics.EmptyId |
| 208 | DuplicateId | Diagnostics.DuplicateInputId, DuplicateResourceId, DuplicateNodeId |
| 209 | UnresolvedReference | Diagnostics.UnresolvedResource, UnresolvedChildNode, UnresolvedInput, UnresolvedOutput |
| 210 | InputKindMismatch | Diagnostics.NodeNamedAsFloat, ResourceNamedAsFloat |
| 211 | ResourceKindMismatch | Diagnostics.SequenceNamesBlendSpaceResource, BlendSpaceNamesSequenceResource |
| 212 | InvalidBool | Diagnostics.InvalidBool |
| 213 | InvalidNumber | Diagnostics.NanIsNotANumber, InfIsNotANumber, TrailingJunkIsNotANumber, InvalidDefault |
| 214 | InvalidRemap | Diagnostics.RemapNeedsBothRanges, RemapNeedsTwoNumbers, RemapEqualEndpoints |
| 215 | InvalidSource | Diagnostics.InvalidSource |
| 300 | MissingOutput | Diagnostics.MissingOutput |
| 301 | MultipleOutputs | Diagnostics.OutputWithWhitespace, OutputWithComma |
| 302 | Cycle | Diagnostics.SelfReferenceIsACycle, ReferencedOutputIsACycle |
| 303 | FanOut | Diagnostics.SharedChildIsFanOut |
| 304 | Unreachable | Diagnostics.UnreferencedNodeIsUnreachable |
| 400-407 | Limit* | Limits.ByteLimitFailsBeforeParsing, ElementLimit, DepthLimit, AttributeLimit, InputLimit, ResourceLimit, NodeLimit, IdLengthLimit |
| 408 | LimitDiagnostics | Limits.DiagnosticListIsBounded |
| 500-503, 505 | Path* / FileReadFailed | SourcePath.* |
| 504 | PathOutsideProject | defensive; no public input reaches it |
