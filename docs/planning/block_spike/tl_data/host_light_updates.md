
jit: ? rounds
| cart | median ms | p99 ms | median / flat | p99 / flat | mean + ms | typical median | units |
|---|---|---|---|---|---|---|---|
| bt_edit_none | 0.001 | 0.001 |  |  |  | 0.001 | 20416 |
| bt_edit_ground | 0.029 | 0.031 |  |  |  | 0.031 | 27917 |
| bt_edit_lampcave | 0.241 | 0.259 |  |  |  | 0.258 | 45156 |
| bt_edit_shaft | 0.310 | 0.324 |  |  |  | 0.332 | 53316 |
| bt_relight_hash | 0.638 | 0.649 |  |  |  | 0.649 | 20405 |
| bt_edit_lampsky | 1.017 | 1.122 |  |  |  | 1.190 | 128116 |
| bt_relight | 3.315 | 3.496 |  |  |  | 3.485 | 20405 |

wasm: ? rounds
| cart | median ms | p99 ms | median / flat | p99 / flat | mean + ms | typical median | units |
|---|---|---|---|---|---|---|---|
| bt_edit_none | 0.005 | 0.007 |  |  |  | 0.006 | 20416 |
| bt_edit_ground | 0.261 | 0.275 |  |  |  | 0.278 | 27917 |
| bt_edit_lampcave | 0.552 | 0.613 |  |  |  | 0.611 | 45156 |
| bt_relight_hash | 0.642 | 0.654 |  |  |  | 0.656 | 20405 |
| bt_edit_shaft | 0.717 | 0.750 |  |  |  | 0.754 | 53316 |
| bt_edit_lampsky | 2.578 | 2.944 |  |  |  | 2.906 | 128116 |
| bt_relight | 3.839 | 4.052 |  |  |  | 4.112 | 20405 |
