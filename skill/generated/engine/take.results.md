# `take` result fields

Generated from the command registry. Every field of the results too large to print whole in [`take.md`](take.md), one table per shape: an object's members as `field.member`, a list's items as `field[]` (`field[].member`), a map's values as `field.<key>`. Required is relative to the enclosing object. The exact JSON Schema: `registry.describe {command}` or `registry --markdown`.

## `take.comp@1`

Back to [`take.comp@1`](take.md#takecomp1).

**`comp_result`** (object)

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `pieces` | array of object | yes |  |
| `pieces[].item` | string | yes |  |
| `pieces[].from` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `pieces[].to` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `pieces[].take` | string | yes |  |
| `pieces[].index` | integer | yes |  |
| `pieces[].name` | string | yes |  |
| `pieces[].fade_in` | number | yes | Seconds. |
| `pieces[].fade_out` | number | yes | Seconds. |
| `pieces[].fade_in_shape` | string | yes | One of: cos, linear. |
| `pieces[].fade_out_shape` | string | yes | One of: cos, linear. |
| `crossfade` | number | yes | Seconds. |
| `crossfade_shape` | string | yes | One of: cos, linear. |
| `uniform` | boolean | yes |  |
| `differing_seams` | array of object | yes |  |
| `differing_seams[].seam` | integer | yes | 0: between the first two pieces. |
| `differing_seams[].at` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `differing_seams[].left` | string | yes |  |
| `differing_seams[].right` | string | yes |  |
| `differing_seams[].crossfade` | number | yes | This seam's own crossfade, seconds. |
| `differing_seams[].crossfade_shape` | string | yes | One of: cos, linear. |
| `members` | array of object | yes |  |
| `members[].track` | string | yes |  |
| `members[].pieces` | array of object | yes |  |
| `members[].pieces[].item` | string | yes |  |
| `members[].pieces[].from` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `members[].pieces[].to` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `members[].pieces[].take` | string | yes |  |
| `members[].pieces[].index` | integer | yes |  |
| `members[].pieces[].name` | string | yes |  |
| `members[].pieces[].fade_in` | number | yes | Seconds. |
| `members[].pieces[].fade_out` | number | yes | Seconds. |
| `members[].pieces[].fade_in_shape` | string | yes | One of: cos, linear. |
| `members[].pieces[].fade_out_shape` | string | yes | One of: cos, linear. |
| `members[].crossfade` | number | yes | Seconds. |
| `members[].crossfade_shape` | string | yes | One of: cos, linear. |
| `members[].uniform` | boolean | yes |  |
| `members[].differing_seams` | array of object | yes |  |
| `members[].differing_seams[].seam` | integer | yes | 0: between the first two pieces. |
| `members[].differing_seams[].at` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `members[].differing_seams[].left` | string | yes |  |
| `members[].differing_seams[].right` | string | yes |  |
| `members[].differing_seams[].crossfade` | number | yes | This seam's own crossfade, seconds. |
| `members[].differing_seams[].crossfade_shape` | string | yes | One of: cos, linear. |
| `differing_members` | array of string | yes |  |
| `skipped_tracks` | array of object | yes |  |
| `skipped_tracks[].track` | string | yes |  |
| `skipped_tracks[].reason` | string | yes | no_item: the track has no item over the comp. one_take: its items over the comp have one take each, so there is nothing to comp; they are left as they are. One of: no_item, one_take. |
| `warnings` | array of object |  |  |

## `take.comp.get@1`

Back to [`take.comp.get@1`](take.md#takecompget1).

**`comp_result`** (object)

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `pieces` | array of object | yes |  |
| `pieces[].item` | string | yes |  |
| `pieces[].from` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `pieces[].to` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `pieces[].take` | string | yes |  |
| `pieces[].index` | integer | yes |  |
| `pieces[].name` | string | yes |  |
| `pieces[].fade_in` | number | yes | Seconds. |
| `pieces[].fade_out` | number | yes | Seconds. |
| `pieces[].fade_in_shape` | string | yes | One of: cos, linear. |
| `pieces[].fade_out_shape` | string | yes | One of: cos, linear. |
| `crossfade` | number | yes | Seconds. |
| `crossfade_shape` | string | yes | One of: cos, linear. |
| `uniform` | boolean | yes |  |
| `differing_seams` | array of object | yes |  |
| `differing_seams[].seam` | integer | yes | 0: between the first two pieces. |
| `differing_seams[].at` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `differing_seams[].left` | string | yes |  |
| `differing_seams[].right` | string | yes |  |
| `differing_seams[].crossfade` | number | yes | This seam's own crossfade, seconds. |
| `differing_seams[].crossfade_shape` | string | yes | One of: cos, linear. |
| `members` | array of object | yes |  |
| `members[].track` | string | yes |  |
| `members[].pieces` | array of object | yes |  |
| `members[].pieces[].item` | string | yes |  |
| `members[].pieces[].from` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `members[].pieces[].to` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `members[].pieces[].take` | string | yes |  |
| `members[].pieces[].index` | integer | yes |  |
| `members[].pieces[].name` | string | yes |  |
| `members[].pieces[].fade_in` | number | yes | Seconds. |
| `members[].pieces[].fade_out` | number | yes | Seconds. |
| `members[].pieces[].fade_in_shape` | string | yes | One of: cos, linear. |
| `members[].pieces[].fade_out_shape` | string | yes | One of: cos, linear. |
| `members[].crossfade` | number | yes | Seconds. |
| `members[].crossfade_shape` | string | yes | One of: cos, linear. |
| `members[].uniform` | boolean | yes |  |
| `members[].differing_seams` | array of object | yes |  |
| `members[].differing_seams[].seam` | integer | yes | 0: between the first two pieces. |
| `members[].differing_seams[].at` | number or string | yes | Quantity strings are range-checked by the server. Unit: beats. |
| `members[].differing_seams[].left` | string | yes |  |
| `members[].differing_seams[].right` | string | yes |  |
| `members[].differing_seams[].crossfade` | number | yes | This seam's own crossfade, seconds. |
| `members[].differing_seams[].crossfade_shape` | string | yes | One of: cos, linear. |
| `differing_members` | array of string | yes |  |
| `skipped_tracks` | array of object | yes |  |
| `skipped_tracks[].track` | string | yes |  |
| `skipped_tracks[].reason` | string | yes | no_item: the track has no item over the comp. one_take: its items over the comp have one take each, so there is nothing to comp; they are left as they are. One of: no_item, one_take. |
| `warnings` | array of object |  |  |
