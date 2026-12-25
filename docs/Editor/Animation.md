# Animation

Skeletal animation for rigged models.

## Setting up a character

1. Import a rigged model (FBX or glTF). Right-click it in the Content Browser and choose
   **Extract Skeleton and Animations**. This writes `<model>.lskel` and one `.lanim` per clip beside it.
2. Add the **Skeleton** component to the entity that draws the mesh, pick the skeleton, then a **Clip**
   or a **Graph**.

The Skeleton section previews the pose in the editor without moving the entity or changing the scene.

## Animation graph

Create an **Animation Graph** in the Content Browser and open it in the Node Canvas. A graph has
parameters (Float, Bool, Trigger), states, and transitions that fire when their conditions hold.

**Blend spaces.** In a state, set **Blend by** to a Float parameter and add points: a clip and the value
where it plays alone (idle at 0, walk at 2, run at 5). Between two points the clips mix and stay in step.

**Layers.** **Add Layer** puts a second state machine over the base one, for example an attack over a
walk. In its **Layer** tab, choose the bones it moves (each with everything below it), a fixed or
parameter-driven weight, and **Additive** to add a clip's change from its first frame. A state with no clip
lets the layer fade out.

## Footsteps and other events

In the Skeleton section, open **Events** under the preview. Scrub to the frame, press **Add at Playhead**,
name it, pick a sound, and **Save Events**. The sound plays at the entity when the clip passes that moment,
and a script receives `OnAnimationEvent(name, argument)`.

The events are saved in `<model>.events.yaml` beside the model, so extracting the model again keeps them.
Saving rewrites that file; comments in it are not kept.

## Scripting

`SkeletonComponent` in C# sets graph parameters, switches states, reads bone transforms and attaches
entities to bones.
