# TreeComponent

`public class TreeComponent : Component`

A tree grown from a seed at the entity. Seed 0 (the default) gives each entity a tree of its own.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Age` | `float` | get, set | 0 a sapling, 0.5 grown, 1 old. |
| `Condition` | `TreeCondition` | get, set | Living, dead standing, or fallen. |
| `Quality` | `float` | get, set | Below 1: fewer, larger leaves. |
| `Seed` | `int` | get, set | Which tree of the species, up to 1,000,000. |
| `Species` | `TreeSpecies` | get, set | Which kind of tree. |
| `Visible` | `bool` | get, set | Whether the tree is drawn. |

[All types](index)
