# Godot 4.8 API quick reference

> Generated from `doc/classes/*.xml` by `tools/godot_docs.py`.
> Use `python tools/godot_docs.py search --query ...` for the full 833-class index.

## Node
Inherits: `Object`

Base class for all scene objects.

| Signature | Notes |
|---|---|
| `void _enter_tree()` | Called when the node enters the [SceneTree] (e.g. upon instantiating, scene changing, or after calling [method add_child] in a script). If the node has children, its [method _enter |
| `void _exit_tree()` | Called when the node is about to leave the [SceneTree] (e.g. upon freeing, scene changing, or after calling [method remove_child] in a script). If the node has children, its [metho |
| `void _get_accessibility_configuration_warnings()` | The elements in the array returned from this method are displayed as warnings in the Scene dock if the script that overrides it is a [code]tool[/code] script, and accessibility war |
| `void _get_configuration_warnings()` | The elements in the array returned from this method are displayed as warnings in the Scene dock if the script that overrides it is a [code]tool[/code] script. Returning an empty ar |
| `void _get_focused_accessibility_element()` | Called during accessibility information updates to determine the currently focused sub-element, should return a sub-element RID or the value returned by [method get_accessibility_e |
| `void _input(event: InputEvent)` | Called when there is an input event. The input event propagates up through the node tree until a node consumes it. It is only called if input processing is enabled, which is done a |
| `void _physics_process(delta: float)` | Called once on each physics tick, and allows Nodes to synchronize their logic with physics ticks. [param delta] is the logical time between physics ticks in seconds and is equal to |
| `void _process(delta: float)` | Called on each idle frame, prior to rendering, and after physics ticks have been processed. [param delta] is the time between frames in seconds. It is only called if processing is  |
| `void _ready()` | Called when the node is "ready", i.e. when both the node and its children have entered the scene tree. If the node has children, their [method _ready] callbacks get triggered first |
| `void _shortcut_input(event: InputEvent)` | Called when an [InputEventKey], [InputEventShortcut], or [InputEventJoypadButton] hasn't been consumed by [method _input] or any GUI [Control] item. It is called before [method _un |
| `void _unhandled_input(event: InputEvent)` | Called when an [InputEvent] hasn't been consumed by [method _input] or any GUI [Control] item. It is called after [method _shortcut_input] and after [method _unhandled_key_input].  |
| `void _unhandled_key_input(event: InputEvent)` | Called when an [InputEventKey] hasn't been consumed by [method _input] or any GUI [Control] item. It is called after [method _shortcut_input] but before [method _unhandled_input].  |
| `void add_child(node: Node, force_readable_name: bool = false, internal: int = 0)` | Adds a child [param node]. Nodes can have any number of children, but every child must have a unique name. Child nodes are automatically deleted when the parent node is deleted, so |
| `void add_sibling(sibling: Node, force_readable_name: bool = false)` | Adds a [param sibling] node to this node's parent, and moves the added sibling right below this node. If [param force_readable_name] is [code]true[/code], improves the readability  |
| `void add_to_group(group: StringName, persistent: bool = false)` | Adds the node to the [param group]. Groups can be helpful to organize a subset of nodes, for example [code]"enemies"[/code] or [code]"collectables"[/code]. See notes in the descrip |
| `void atr(message: String, context: StringName = "")` | Translates a [param message], using the translation catalogs configured in the Project Settings. Further [param context] can be specified to help with the translation. Note that mo |
| `void atr_n(message: String, plural_message: StringName, n: int, context: StringName = "")` | Translates a [param message] or [param plural_message], using the translation catalogs configured in the Project Settings. Further [param context] can be specified to help with the |
| `void call_deferred_thread_group(method: StringName)` | This function is similar to [method Object.call_deferred] except that the call will take place when the node thread group is processed. If the node thread group processes in sub-th |
| `void call_thread_safe(method: StringName)` | This function ensures that the calling of this function will succeed, no matter whether it's being done from a thread or not. If called from a thread that is not allowed to call th |
| `void can_auto_translate()` | Returns [code]true[/code] if this node can automatically translate messages depending on the current locale. See [member auto_translate_mode], [method atr], and [method atr_n]. |
| `void can_process()` | Returns [code]true[/code] if the node can receive processing notifications and input callbacks ([constant NOTIFICATION_PROCESS], [method _input], etc.) from the [SceneTree] and [Vi |
| `void create_tween()` | Creates a new [Tween] and binds it to this node. This is the equivalent of doing: [codeblocks] [gdscript] get_tree().create_tween().bind_node(self) [/gdscript] [csharp] GetTree().C |
| `void duplicate(flags: int = 15)` | Duplicates the node, returning a new node with all of its properties, signals, groups, and children copied from the original, recursively. The behavior can be tweaked through the [ |
| `void find_child(pattern: String, recursive: bool = true, owned: bool = true)` | Finds the first descendant of this node whose [member name] matches [param pattern], returning [code]null[/code] if no match is found. The matching is done against node names, [i]n |
| `void find_children(pattern: String, type: String = "", recursive: bool = true, owned: bool = true)` | Finds all descendants of this node whose names match [param pattern], returning an empty [Array] if no match is found. The matching is done against node names, [i]not[/i] their pat |
| `void find_parent(pattern: String)` | Finds the first ancestor of this node whose [member name] matches [param pattern], returning [code]null[/code] if no match is found. The matching is done through [method String.mat |
| `void get_accessibility_element()` | Returns main accessibility element RID. [b]Note:[/b] This method should be called only during accessibility information updates ([constant NOTIFICATION_ACCESSIBILITY_UPDATE]). |
| `void get_child(idx: int, include_internal: bool = false)` | Fetches a child node by its index. Each child node has an index relative to its siblings (see [method get_index]). The first child is at index 0. Negative values can also be used t |
| `void get_child_count(include_internal: bool = false)` | Returns the number of children of this node. If [param include_internal] is [code]false[/code], internal children are not counted (see [method add_child]'s [code]internal[/code] pa |
| `void get_children(include_internal: bool = false)` | Returns all children of this node inside an [Array]. If [param include_internal] is [code]false[/code], excludes internal children from the returned array (see [method add_child]'s |
| `void get_groups()` | Returns an [Array] of group names that the node has been added to. [b]Note:[/b] To improve performance, the order of group names is [i]not[/i] guaranteed and may vary between proje |
| `void get_index(include_internal: bool = false)` | Returns this node's order among its siblings. The first node's index is [code]0[/code]. See also [method get_child]. If [param include_internal] is [code]false[/code], returns the  |
| `void get_last_exclusive_window()` | Returns the [Window] that contains this node, or the last exclusive child in a chain of windows starting with the one that contains this node. |
| `void get_multiplayer_authority()` | Returns the peer ID of the multiplayer authority for this node. See [method set_multiplayer_authority]. |
| `void get_node(path: NodePath)` | Fetches a node. The [NodePath] can either be a relative path (from this node), or an absolute path (from the [member SceneTree.root]) to a node. If [param path] does not point to a |
| `void get_node_and_resource(path: NodePath)` | Fetches a node and its most nested resource as specified by the [NodePath]'s subname. Returns an [Array] of size [code]3[/code] where: - Element [code]0[/code] is the [Node], or [c |
| `void get_node_or_null(path: NodePath)` | Fetches a node by [NodePath]. Similar to [method get_node], but does not generate an error if [param path] does not point to a valid node. |
| `void get_node_rpc_config()` | Returns a [Dictionary] mapping method names to their RPC configuration defined for this node using [method rpc_config]. [b]Note:[/b] This method only returns the RPC configuration  |
| `void get_orphan_node_ids()` | Returns object IDs of all orphan nodes (nodes outside the [SceneTree]). Used for debugging. [b]Note:[/b] [method get_orphan_node_ids] only works in debug builds. When called in a p |
| `void get_parent()` | Returns this node's parent node, or [code]null[/code] if the node doesn't have a parent. |
| `void get_path()` | Returns the node's absolute path, relative to the [member SceneTree.root]. If the node is not inside the scene tree, this method fails and returns an empty [NodePath]. |
| `void get_path_to(node: Node, use_unique_path: bool = false)` | Returns the relative [NodePath] from this node to the specified [param node]. Both nodes must be in the same [SceneTree] or scene hierarchy, otherwise this method fails and returns |
| `void get_physics_process_delta_time()` | Returns the time elapsed (in seconds) since the last physics callback. This value is identical to [method _physics_process]'s [code]delta[/code] parameter, and is often consistent  |
| `void get_process_delta_time()` | Returns the time elapsed (in seconds) since the last process callback. This value is identical to [method _process]'s [code]delta[/code] parameter, and may vary from frame to frame |
| `void get_scene_instance_load_placeholder()` | Returns [code]true[/code] if this node is an instance load placeholder. See [InstancePlaceholder] and [method set_scene_instance_load_placeholder]. |
| `void get_tree()` | Returns the [SceneTree] that contains this node. If this node is not inside the tree, generates an error and returns [code]null[/code]. See also [method is_inside_tree]. |
| `void get_tree_string()` | Returns the tree as a [String]. Used mainly for debugging purposes. This version displays the path relative to the current node, and is good for copy/pasting into the [method get_n |
| `void get_tree_string_pretty()` | Similar to [method get_tree_string], this returns the tree as a [String]. This version displays a more graphical representation similar to what is displayed in the Scene Dock. It i |
| `void get_viewport()` | Returns the node's closest [Viewport] ancestor, if the node is inside the tree. Otherwise, returns [code]null[/code]. |
| `void get_window()` | Returns the [Window] that contains this node. If the node is in the main window, this is equivalent to getting the root node ([code]get_tree().get_root()[/code]). |
| `void has_node(path: NodePath)` | Returns [code]true[/code] if the [param path] points to a valid node. See also [method get_node]. |
| `void has_node_and_resource(path: NodePath)` | Returns [code]true[/code] if [param path] points to a valid node and its subnames point to a valid [Resource], e.g. [code]Area2D/CollisionShape2D:shape[/code]. Properties that are  |
| `void is_ancestor_of(node: Node)` | Returns [code]true[/code] if the given [param node] is a direct or indirect child of this node. |
| `void is_displayed_folded()` | Returns [code]true[/code] if the node is folded (collapsed) in the Scene dock. This method is intended to be used in editor plugins and tools. See also [method set_display_folded]. |
| `void is_editable_instance(node: Node)` | Returns [code]true[/code] if [param node] has editable children enabled relative to this node. This method is intended to be used in editor plugins and tools. See also [method set_ |
| `void is_greater_than(node: Node)` | Returns [code]true[/code] if the given [param node] occurs later in the scene hierarchy than this node. A node occurring later is usually processed last. |
| `void is_in_group(group: StringName)` | Returns [code]true[/code] if this node has been added to the given [param group]. See [method add_to_group] and [method remove_from_group]. See also notes in the description, and t |
| `void is_inside_tree()` | Returns [code]true[/code] if this node is currently inside a [SceneTree]. See also [method get_tree]. |
| `void is_multiplayer_authority()` | Returns [code]true[/code] if the local system is the multiplayer authority of this node. |
| `void is_node_ready()` | Returns [code]true[/code] if the node is ready, i.e. it's inside scene tree and all its children are initialized. [method request_ready] resets it back to [code]false[/code]. |
| `void is_part_of_edited_scene()` | Returns [code]true[/code] if the node is part of the scene currently opened in the editor. |
| `void is_physics_interpolated()` | Returns [code]true[/code] if physics interpolation is enabled for this node (see [member physics_interpolation_mode]). [b]Note:[/b] Interpolation will only be active if both the fl |
| `void is_physics_interpolated_and_enabled()` | Returns [code]true[/code] if physics interpolation is enabled (see [member physics_interpolation_mode]) [b]and[/b] enabled in the [SceneTree]. This is a convenience version of [met |
| `void is_physics_processing()` | Returns [code]true[/code] if physics processing is enabled (see [method set_physics_process]). |
| `void is_physics_processing_internal()` | Returns [code]true[/code] if internal physics processing is enabled (see [method set_physics_process_internal]). |
| `void is_processing()` | Returns [code]true[/code] if processing is enabled (see [method set_process]). |
| `void is_processing_input()` | Returns [code]true[/code] if the node is processing input (see [method set_process_input]). |
| `void is_processing_internal()` | Returns [code]true[/code] if internal processing is enabled (see [method set_process_internal]). |
| `void is_processing_shortcut_input()` | Returns [code]true[/code] if the node is processing shortcuts (see [method set_process_shortcut_input]). |
| `void is_processing_unhandled_input()` | Returns [code]true[/code] if the node is processing unhandled input (see [method set_process_unhandled_input]). |
| `void is_processing_unhandled_key_input()` | Returns [code]true[/code] if the node is processing unhandled key input (see [method set_process_unhandled_key_input]). |
| `void move_child(child_node: Node, to_index: int)` | Moves [param child_node] to the given index. A node's index is the order among its siblings. If [param to_index] is negative, the index is counted from the end of the list. See als |
| `void notify_deferred_thread_group(what: int)` | Similar to [method call_deferred_thread_group], but for notifications. |
| `void notify_thread_safe(what: int)` | Similar to [method call_thread_safe], but for notifications. |
| `void print_orphan_nodes()` | Prints all orphan nodes (nodes outside the [SceneTree]). Useful for debugging. [b]Note:[/b] This method only works in debug builds. It does nothing in a project exported in release |
| `void print_tree()` | Prints the node and its children to the console, recursively. The node does not have to be inside the tree. This method outputs [NodePath]s relative to this node, and is good for c |
| `void print_tree_pretty()` | Prints the node and its children to the console, recursively. The node does not have to be inside the tree. Similar to [method print_tree], but the graphical representation looks l |
| `void propagate_call(method: StringName, args: Array = [], parent_first: bool = false)` | Calls the given [param method] name, passing [param args] as arguments, on this node and all of its children, recursively. If [param parent_first] is [code]true[/code], the method  |
| `void propagate_notification(what: int)` | Calls [method Object.notification] with [param what] on this node and all of its children, recursively. |
| `void queue_accessibility_update()` | Queues an accessibility information update for this node. |
| `void queue_free()` | Queues this node to be deleted at the end of the current frame. When deleted, all of its children are deleted as well, and all references to the node and its children become invali |
| `void remove_child(node: Node)` | Removes a child [param node]. The [param node], along with its children, are [b]not[/b] deleted. To delete a node, see [method queue_free]. [b]Note:[/b] When this node is inside th |
| `void remove_from_group(group: StringName)` | Removes the node from the given [param group]. Does nothing if the node is not in the [param group]. See also notes in the description, and the [SceneTree]'s group methods. |
| `void reparent(new_parent: Node, keep_global_transform: bool = true)` | Changes the parent of this [Node] to the [param new_parent]. The node needs to already have a parent. The node's [member owner] is preserved if its owner is still reachable from th |
| `void replace_by(node: Node, keep_groups: bool = false)` | Replaces this node by the given [param node]. All children of this node are moved to [param node]. If [param keep_groups] is [code]true[/code], the [param node] is added to the sam |
| `void request_ready()` | Requests [method _ready] to be called again the next time the node enters the tree. Does [b]not[/b] immediately call [method _ready]. [b]Note:[/b] This method only affects the curr |
| `void reset_physics_interpolation()` | When physics interpolation is active, moving a node to a radically different transform (such as placement within a level) can result in a visible glitch as the object is rendered m |
| `void rpc(method: StringName)` | Sends a remote procedure call request for the given [param method] to peers on the network (and locally), sending additional arguments to the method called by the RPC. The call req |
| `void rpc_config(method: StringName, config: Variant)` | Changes the RPC configuration for the given [param method]. [param config] should either be [code]null[/code] to disable the feature (as by default), or a [Dictionary] containing t |
| `void rpc_id(peer_id: int, method: StringName)` | Sends a [method rpc] to a specific peer identified by [param peer_id] (see [method MultiplayerPeer.set_target_peer]). May return [constant OK] if the call is successful, [constant  |
| `void set_deferred_thread_group(property: StringName, value: Variant)` | Similar to [method call_deferred_thread_group], but for setting properties. |
| `void set_display_folded(fold: bool)` | If set to [code]true[/code], the node appears folded in the Scene dock. As a result, all of its children are hidden. This method is intended to be used in editor plugins and tools, |
| `void set_editable_instance(node: Node, is_editable: bool)` | Set to [code]true[/code] to allow all nodes owned by [param node] to be available, and editable, in the Scene dock, even if their [member owner] is not the scene root. This method  |
| `void set_multiplayer_authority(id: int, recursive: bool = true)` | Sets the node's multiplayer authority to the peer with the given peer [param id]. The multiplayer authority is the peer that has authority over the node on the network. Defaults to |
| `void set_physics_process(enable: bool)` | If set to [code]true[/code], enables physics (fixed framerate) processing. When a node is being processed, it will receive a [constant NOTIFICATION_PHYSICS_PROCESS] at a fixed (usu |
| `void set_physics_process_internal(enable: bool)` | If set to [code]true[/code], enables internal physics for this node. Internal physics processing happens in isolation from the normal [method _physics_process] calls and is used by |
| `void set_process(enable: bool)` | If set to [code]true[/code], enables processing. When a node is being processed, it will receive a [constant NOTIFICATION_PROCESS] on every drawn frame (and the [method _process] c |
| `void set_process_input(enable: bool)` | If set to [code]true[/code], enables input processing. [b]Note:[/b] If [method _input] is overridden, this will be automatically enabled before [method _ready] is called. Input pro |
| `void set_process_internal(enable: bool)` | If set to [code]true[/code], enables internal processing for this node. Internal processing happens in isolation from the normal [method _process] calls and is used by some nodes i |
| `void set_process_shortcut_input(enable: bool)` | If set to [code]true[/code], enables shortcut processing for this node. [b]Note:[/b] If [method _shortcut_input] is overridden, this will be automatically enabled before [method _r |
| `void set_process_unhandled_input(enable: bool)` | If set to [code]true[/code], enables unhandled input processing. It enables the node to receive all input that was not previously handled (usually by a [Control]). [b]Note:[/b] If  |
| `void set_process_unhandled_key_input(enable: bool)` | If set to [code]true[/code], enables unhandled key input processing. [b]Note:[/b] If [method _unhandled_key_input] is overridden, this will be automatically enabled before [method  |
| `void set_scene_instance_load_placeholder(load_placeholder: bool)` | If set to [code]true[/code], the node becomes an [InstancePlaceholder] when packed and instantiated from a [PackedScene]. See also [method get_scene_instance_load_placeholder]. |
| `void set_thread_safe(property: StringName, value: Variant)` | Similar to [method call_thread_safe], but for setting properties. |
| `void set_translation_domain_inherited()` | Makes this node inherit the translation domain from its parent node. If this node has no parent, the main translation domain will be used. This is the default behavior for all node |
| `void update_configuration_warnings()` | Refreshes the warnings displayed for this node in the Scene dock. Use [method _get_configuration_warnings] to customize the warning messages to display. |

## Node2D
Inherits: `CanvasItem`

A 2D game object, inherited by all 2D-related nodes. Has a position, rotation, scale, and skew.

| Signature | Notes |
|---|---|
| `void apply_scale(ratio: Vector2)` | Multiplies the current scale by the [param ratio] vector. |
| `void get_angle_to(point: Vector2)` | Returns the angle between the node and the [param point] in radians. See also [method look_at]. [url=https://raw.githubusercontent.com/godotengine/godot-docs/master/img/node2d_get_ |
| `void get_relative_transform_to_parent(parent: Node)` | Returns the [Transform2D] relative to this node's parent. |
| `void global_translate(offset: Vector2)` | Adds the [param offset] vector to the node's global position. |
| `void look_at(point: Vector2)` | Rotates the node so that its local +X axis points towards the [param point], which is expected to use global coordinates. This method is a combination of both [method rotate] and [ |
| `void move_local_x(delta: float, scaled: bool = false)` | Applies a local translation on the node's X axis with the amount specified in [param delta]. If [param scaled] is [code]false[/code], normalizes the movement to occur independently |
| `void move_local_y(delta: float, scaled: bool = false)` | Applies a local translation on the node's Y axis with the amount specified in [param delta]. If [param scaled] is [code]false[/code], normalizes the movement to occur independently |
| `void rotate(radians: float)` | Applies a rotation to the node, in radians, starting from its current rotation. This is equivalent to [code]rotation += radians[/code]. |
| `void to_global(local_point: Vector2)` | Transforms the provided local position into a position in global coordinate space. The input is expected to be local relative to the [Node2D] it is called on. e.g. Applying this me |
| `void to_local(global_point: Vector2)` | Transforms the provided global position into a position in local coordinate space. The output will be local relative to the [Node2D] it is called on. e.g. It is appropriate for det |
| `void translate(offset: Vector2)` | Translates the node by the given [param offset] in local coordinates. This is equivalent to [code]position += offset[/code]. |

## Node3D
Inherits: `Node`

Base object in 3D space, inherited by all 3D nodes.

| Signature | Notes |
|---|---|
| `void add_gizmo(gizmo: Node3DGizmo)` | Attaches the given [param gizmo] to this node. Only works in the editor. [b]Note:[/b] [param gizmo] should be an [EditorNode3DGizmo]. The argument type is [Node3DGizmo] to avoid de |
| `void clear_gizmos()` | Clears all [EditorNode3DGizmo] objects attached to this node. Only works in the editor. |
| `void clear_subgizmo_selection()` | Deselects all subgizmos for this node. Useful to call when the selected subgizmo may no longer exist after a property change. Only works in the editor. |
| `void force_update_transform()` | Forces the node's [member global_transform] to update, by sending [constant NOTIFICATION_TRANSFORM_CHANGED]. Fails if the node is not inside the tree. [b]Note:[/b] For performance  |
| `void get_gizmos()` | Returns all the [EditorNode3DGizmo] objects attached to this node. Only works in the editor. |
| `void get_global_transform_interpolated()` | When using physics interpolation, there will be circumstances in which you want to know the interpolated (displayed) transform of a node rather than the standard transform (which m |
| `void get_parent_node_3d()` | Returns the parent [Node3D] that directly affects this node's [member global_transform]. Returns [code]null[/code] if no parent exists, the parent is not a [Node3D], or [member top |
| `void get_world_3d()` | Returns the [World3D] this node is registered to. Usually, this is the same as the world used by this node's viewport (see [method Node.get_viewport] and [method Viewport.find_worl |
| `void global_rotate(axis: Vector3, angle: float)` | Rotates this node's [member global_basis] around the global [param axis] by the given [param angle], in radians. This operation is calculated in global space (relative to the world |
| `void global_scale(scale: Vector3)` | Scales this node's [member global_basis] by the given [param scale] factor. This operation is calculated in global space (relative to the world) and preserves the [member global_po |
| `void global_translate(offset: Vector3)` | Adds the given translation [param offset] to the node's [member global_position] in global space (relative to the world). |
| `void hide()` | Prevents this node from being rendered. Equivalent to setting [member visible] to [code]false[/code]. This is the opposite of [method show]. |
| `void is_local_transform_notification_enabled()` | Returns [code]true[/code] if the node receives [constant NOTIFICATION_LOCAL_TRANSFORM_CHANGED] whenever [member transform] changes. This is enabled with [method set_notify_local_tr |
| `void is_scale_disabled()` | Returns [code]true[/code] if this node's [member global_transform] is automatically orthonormalized. This results in this node not appearing distorted, as if its global scale were  |
| `void is_transform_notification_enabled()` | Returns [code]true[/code] if the node receives [constant NOTIFICATION_TRANSFORM_CHANGED] whenever [member global_transform] changes. This is enabled with [method set_notify_transfo |
| `void is_visible_in_tree()` | Returns [code]true[/code] if this node is inside the scene tree and the [member visible] property is [code]true[/code] for this node and all of its [Node3D] ancestors [i]in sequenc |
| `void look_at(target: Vector3, up: Vector3 = Vector3(0, 1, 0), use_model_front: bool = false)` | Rotates the node so that the local forward axis (-Z, [constant Vector3.FORWARD]) points toward the [param target] position. This operation is calculated in global space (relative t |
| `void look_at_from_position(position: Vector3, target: Vector3, up: Vector3 = Vector3(0, 1, 0), use_model_front: bool = false)` | Moves the node to the specified [param position], then rotates the node to point toward the [param target] position, similar to [method look_at]. This operation is calculated in gl |
| `void orthonormalize()` | Orthonormalizes this node's [member basis]. This method sets this node's [member scale] to [constant Vector3.ONE] (or its negative counterpart), but preserves the [member position] |
| `void rotate(axis: Vector3, angle: float)` | Rotates this node's [member basis] around the [param axis] by the given [param angle], in radians. This operation is calculated in parent space (relative to the parent) and preserv |
| `void rotate_object_local(axis: Vector3, angle: float)` | Rotates this node's [member basis] around the [param axis] by the given [param angle], in radians. This operation is calculated in local space (relative to this node) and preserves |
| `void rotate_x(angle: float)` | Rotates this node's [member basis] around the X axis by the given [param angle], in radians. This operation is calculated in parent space (relative to the parent) and preserves the |
| `void rotate_y(angle: float)` | Rotates this node's [member basis] around the Y axis by the given [param angle], in radians. This operation is calculated in parent space (relative to the parent) and preserves the |
| `void rotate_z(angle: float)` | Rotates this node's [member basis] around the Z axis by the given [param angle], in radians. This operation is calculated in parent space (relative to the parent) and preserves the |
| `void scale_object_local(scale: Vector3)` | Scales this node's [member basis] by the given [param scale] factor. This operation is calculated in local space (relative to this node) and preserves the [member position]. |
| `void set_disable_scale(disable: bool)` | If [code]true[/code], this node's [member global_transform] is automatically orthonormalized. This results in this node not appearing distorted, as if its global scale were set to  |
| `void set_identity()` | Sets this node's [member transform] to [constant Transform3D.IDENTITY], which resets all transformations in parent space ([member position], [member rotation], and [member scale]). |
| `void set_ignore_transform_notification(enabled: bool)` | If [code]true[/code], the node will not receive [constant NOTIFICATION_TRANSFORM_CHANGED] or [constant NOTIFICATION_LOCAL_TRANSFORM_CHANGED]. It may useful to call this method when |
| `void set_notify_local_transform(enable: bool)` | If [code]true[/code], the node will receive [constant NOTIFICATION_LOCAL_TRANSFORM_CHANGED] whenever [member transform] changes. [b]Note:[/b] Some 3D nodes such as [CSGShape3D] or  |
| `void set_notify_transform(enable: bool)` | If [code]true[/code], the node will receive [constant NOTIFICATION_TRANSFORM_CHANGED] whenever [member global_transform] changes. [b]Note:[/b] Most 3D nodes such as [VisualInstance |
| `void set_subgizmo_selection(gizmo: Node3DGizmo, id: int, transform: Transform3D)` | Selects the [param gizmo]'s subgizmo with the given [param id] and sets its transform. Only works in the editor. [b]Note:[/b] The gizmo object would typically be an instance of [Ed |
| `void show()` | Allows this node to be rendered. Equivalent to setting [member visible] to [code]true[/code]. This is the opposite of [method hide]. |
| `void to_global(local_point: Vector3)` | Returns the [param local_point] converted from this node's local space to global space. This is the opposite of [method to_local]. |
| `void to_local(global_point: Vector3)` | Returns the [param global_point] converted from global space to this node's local space. This is the opposite of [method to_global]. |
| `void translate(offset: Vector3)` | Adds the given translation [param offset] to the node's position, in local space (relative to this node). [b]Note:[/b] Prefer using [method translate_object_local], instead, as thi |
| `void translate_object_local(offset: Vector3)` | Adds the given translation [param offset] to the node's position, in local space (relative to this node). |
| `void update_gizmos()` | Updates all the [EditorNode3DGizmo] objects attached to this node. Only works in the editor. |

## SceneTree
Inherits: `MainLoop`

Manages the game loop via a hierarchy of nodes.

| Signature | Notes |
|---|---|
| `void call_group(group: StringName, method: StringName)` | Calls [param method] on each node inside this tree added to the given [param group]. You can pass arguments to [param method] by specifying them at the end of this method call. Nod |
| `void call_group_flags(flags: int, group: StringName, method: StringName)` | Calls the given [param method] on each node inside this tree added to the given [param group]. Use [param flags] to customize this method's behavior (see [enum GroupCallFlags]). Ad |
| `void change_scene_to_file(path: String)` | Changes the running scene to the one at the given [param path], after loading it into a [PackedScene] and creating a new instance. Returns [constant OK] on success, [constant ERR_C |
| `void change_scene_to_node(node: Node)` | Changes the running scene to the provided [Node]. Useful when you want to set up the new scene before changing. Returns [constant OK] on success, [constant ERR_INVALID_PARAMETER] i |
| `void change_scene_to_packed(packed_scene: PackedScene)` | Changes the running scene to a new instance of the given [PackedScene] (which must be valid). Returns [constant OK] on success, [constant ERR_CANT_CREATE] if the scene cannot be in |
| `void create_timer(time_sec: float, process_always: bool = true, process_in_physics: bool = false, ignore_time_scale: bool = false)` | Returns a new [SceneTreeTimer]. After [param time_sec] in seconds have passed, the timer will emit [signal SceneTreeTimer.timeout] and will be automatically freed. If [param proces |
| `void create_tween()` | Creates and returns a new [Tween] processed in this tree. The Tween will start automatically on the next process frame or physics frame (depending on its [enum Tween.TweenProcessMo |
| `void get_first_node_in_group(group: StringName)` | Returns the first [Node] found inside the tree, that has been added to the given [param group], in scene hierarchy order. Returns [code]null[/code] if no match is found. See also [ |
| `void get_frame()` | Returns how many physics process steps have been processed, since the application started. This is [i]not[/i] a measurement of elapsed time. See also [signal physics_frame]. For th |
| `void get_multiplayer(for_path: NodePath = NodePath(""))` | Searches for the [MultiplayerAPI] configured for the given path, if one does not exist it searches the parent paths until one is found. If the path is empty, or none is found, the  |
| `void get_node_count()` | Returns the number of nodes inside this tree. |
| `void get_node_count_in_group(group: StringName)` | Returns the number of nodes assigned to the given group. |
| `void get_nodes_in_group(group: StringName)` | Returns an [Array] containing all nodes inside this tree, that have been added to the given [param group], in scene hierarchy order. |
| `void get_processed_tweens()` | Returns an [Array] of currently existing [Tween]s in the tree, including paused tweens. |
| `void has_group(name: StringName)` | Returns [code]true[/code] if a node added to the given group [param name] exists in the tree. |
| `void is_accessibility_enabled()` | Returns [code]true[/code] if accessibility features are enabled, and accessibility information updates are actively processed. |
| `void is_accessibility_supported()` | Returns [code]true[/code] if accessibility features are supported by the OS and enabled in project settings. |
| `void notify_group(group: StringName, notification: int)` | Calls [method Object.notification] with the given [param notification] to all nodes inside this tree added to the [param group]. See also [url=$DOCS_URL/tutorials/best_practices/go |
| `void notify_group_flags(call_flags: int, group: StringName, notification: int)` | Calls [method Object.notification] with the given [param notification] to all nodes inside this tree added to the [param group]. Use [param call_flags] to customize this method's b |
| `void queue_delete(obj: Object)` | Queues the given [param obj] to be deleted, calling its [method Object.free] at the end of the current frame. This method is similar to [method Node.queue_free]. |
| `void quit(exit_code: int = 0)` | Quits the application at the end of the current iteration, with the given [param exit_code]. By convention, an exit code of [code]0[/code] indicates success, whereas any other exit |
| `void reload_current_scene()` | Reloads the currently active scene, replacing [member current_scene] with a new instance of its original [PackedScene]. Returns [constant OK] on success, [constant ERR_UNCONFIGURED |
| `void set_group(group: StringName, property: String, value: Variant)` | Sets the given [param property] to [param value] on all nodes inside this tree added to the given [param group]. Nodes that do not have the [param property] are ignored. See also [ |
| `void set_group_flags(call_flags: int, group: StringName, property: String, value: Variant)` | Sets the given [param property] to [param value] on all nodes inside this tree added to the given [param group]. Nodes that do not have the [param property] are ignored. Use [param |
| `void set_multiplayer(multiplayer: MultiplayerAPI, root_path: NodePath = NodePath(""))` | Sets a custom [MultiplayerAPI] with the given [param root_path] (controlling also the relative subpaths), or override the default one if [param root_path] is empty. [b]Note:[/b] No |
| `void unload_current_scene()` | If a current scene is loaded, calling this method will unload it. |

## Viewport
Inherits: `Node`

Abstract base class for viewports. Encapsulates drawing and interaction with a game world.

| Signature | Notes |
|---|---|
| `void find_world_2d()` | Returns the first valid [World2D] for this viewport, searching the [member world_2d] property of itself and any Viewport ancestor. |
| `void find_world_3d()` | Returns the first valid [World3D] for this viewport, searching the [member world_3d] property of itself and any Viewport ancestor. |
| `void get_audio_listener_2d()` | Returns the currently active 2D audio listener. Returns [code]null[/code] if there are no active 2D audio listeners, in which case the active 2D camera will be treated as listener. |
| `void get_audio_listener_3d()` | Returns the currently active 3D audio listener. Returns [code]null[/code] if there are no active 3D audio listeners, in which case the active 3D camera will be treated as listener. |
| `void get_camera_2d()` | Returns the currently active 2D camera. Returns [code]null[/code] if there are no active cameras. [b]Note:[/b] If called while the [i]Camera Override[/i] system is active in editor |
| `void get_camera_3d()` | Returns the currently active 3D camera. Returns [code]null[/code] if there are no active cameras. [b]Note:[/b] If called while the [i]Camera Override[/i] system is active in editor |
| `void get_canvas_cull_mask_bit(layer: int)` | Returns an individual bit on the rendering layer mask. |
| `void get_embedded_subwindows()` | Returns a list of the visible embedded [Window]s inside the viewport. [b]Note:[/b] [Window]s inside other viewports will not be listed. |
| `void get_final_transform()` | Returns the transform from the viewport's coordinate system to the embedder's coordinate system. |
| `void get_mouse_position()` | Returns the mouse's position in this [Viewport] using the coordinate system of this [Viewport]. |
| `void get_oversampling()` | Returns viewport oversampling factor. |
| `void get_positional_shadow_atlas_quadrant_subdiv(quadrant: int)` | Returns the positional shadow atlas quadrant subdivision of the specified quadrant. |
| `void get_render_info(type: int, info: int)` | Returns rendering statistics of the given type. |
| `void get_screen_transform()` | Returns the transform from the Viewport's coordinates to the screen coordinates of the containing window manager window. |
| `void get_stretch_transform()` | Returns the automatically computed 2D stretch transform, taking the [Viewport]'s stretch settings into account. The final value is multiplied by [member Window.content_scale_factor |
| `void get_texture()` | Returns the viewport's texture. [b]Note:[/b] When trying to store the current texture (e.g. in a file), it might be completely black or outdated if used too early, especially when  |
| `void get_viewport_rid()` | Returns the viewport's RID from the [RenderingServer]. |
| `void get_visible_rect()` | Returns the visible rectangle in global screen coordinates. |
| `void gui_cancel_drag()` | Cancels the drag operation that was previously started through [method Control._get_drag_data] or forced with [method Control.force_drag]. |
| `void gui_get_drag_data()` | Returns the drag data from the GUI, that was previously returned by [method Control._get_drag_data]. |
| `void gui_get_drag_description()` | Returns the human-readable description of the drag data, used for assistive apps. |
| `void gui_get_focus_owner()` | Returns the currently focused [Control] within this viewport. If no [Control] is focused, returns [code]null[/code]. |
| `void gui_get_hovered_control()` | Returns the [Control] that the mouse is currently hovering over in this viewport. If no [Control] has the cursor, returns [code]null[/code]. Typically the leaf [Control] node or de |
| `void gui_is_drag_successful()` | Returns [code]true[/code] if the drag operation is successful. |
| `void gui_is_dragging()` | Returns [code]true[/code] if a drag operation is currently ongoing and where the drop action could happen in this viewport. Alternative to [constant Node.NOTIFICATION_DRAG_BEGIN] a |
| `void gui_release_focus()` | Removes the focus from the currently focused [Control] within this viewport. If no [Control] has the focus, does nothing. |
| `void gui_set_drag_description(description: String)` | Sets the human-readable description of the drag data to [param description], used for assistive apps. |
| `void is_input_handled()` | Returns whether the current [InputEvent] has been handled. Input events are not handled until [method set_input_as_handled] has been called during the lifetime of an [InputEvent].  |
| `void notify_mouse_entered()` | Inform the Viewport that the mouse has entered its area. Use this function before sending an [InputEventMouseButton] or [InputEventMouseMotion] to the [Viewport] with [method Viewp |
| `void notify_mouse_exited()` | Inform the Viewport that the mouse has left its area. Use this function when the node that displays the viewport notices the mouse has left the area of the displayed viewport. See  |
| `void push_input(event: InputEvent, in_local_coords: bool = false)` | Triggers the given [param event] in this [Viewport]. This can be used to pass an [InputEvent] between viewports, or to locally apply inputs that were sent over the network or saved |
| `void push_text_input(text: String)` | Helper method which calls the [code]set_text()[/code] method on the currently focused [Control], provided that it is defined (e.g. if the focused Control is [Button] or [LineEdit]) |
| `void push_unhandled_input(event: InputEvent, in_local_coords: bool = false)` | Triggers the given [param event] in this [Viewport]. This can be used to pass an [InputEvent] between viewports, or to locally apply inputs that were sent over the network or saved |
| `void set_canvas_cull_mask_bit(layer: int, enable: bool)` | Set/clear individual bits on the rendering layer mask. This simplifies editing this [Viewport]'s layers. |
| `void set_input_as_handled()` | Stops the input from propagating further up the [SceneTree]. [b]Note:[/b] This does not affect the methods in [Input], only the way events are propagated. |
| `void set_positional_shadow_atlas_quadrant_subdiv(quadrant: int, subdiv: int)` | Sets the number of subdivisions to use in the specified quadrant. A higher number of subdivisions allows you to have more shadows in the scene at once, but reduces the quality of t |
| `void update_mouse_cursor_state()` | Force instantly updating the display based on the current mouse cursor position. This includes updating the mouse cursor shape and sending necessary [signal Control.mouse_entered], |
| `void warp_mouse(position: Vector2)` | Moves the mouse pointer to the specified position in this [Viewport] using the coordinate system of this [Viewport]. [b]Note:[/b] [method warp_mouse] is only supported on Windows,  |

## Window
Inherits: `Viewport`

Base class for all windows, dialogs, and popups.

| Signature | Notes |
|---|---|
| `void _get_contents_minimum_size()` | Virtual method to be implemented by the user. Overrides the value returned by [method get_contents_minimum_size]. |
| `void add_theme_color_override(name: StringName, color: Color)` | Creates a local override for a theme [Color] with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be r |
| `void add_theme_constant_override(name: StringName, constant: int)` | Creates a local override for a theme constant with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be  |
| `void add_theme_font_override(name: StringName, font: Font)` | Creates a local override for a theme [Font] with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be re |
| `void add_theme_font_size_override(name: StringName, font_size: int)` | Creates a local override for a theme font size with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be |
| `void add_theme_icon_override(name: StringName, texture: Texture2D)` | Creates a local override for a theme icon with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be remo |
| `void add_theme_sound_override(name: StringName, sound: AudioStream)` | Creates a local override for a theme sound with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be rem |
| `void add_theme_stylebox_override(name: StringName, stylebox: StyleBox)` | Creates a local override for a theme [StyleBox] with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can b |
| `void begin_bulk_theme_override()` | Prevents [code]*_theme_*_override[/code] methods from emitting [constant NOTIFICATION_THEME_CHANGED] until [method end_bulk_theme_override] is called. |
| `void can_draw()` | Returns whether the window is being drawn to the screen. |
| `void child_controls_changed()` | Requests an update of the [Window] size to fit underlying [Control] nodes. |
| `void end_bulk_theme_override()` | Ends a bulk theme override update. See [method begin_bulk_theme_override]. |
| `void get_contents_minimum_size()` | Returns the combined minimum size from the child [Control] nodes of the window. Use [method child_controls_changed] to update it when child nodes have changed. The value returned b |
| `void get_flag(flag: int)` | Returns [code]true[/code] if the [param flag] is set. |
| `void get_focused_window()` | Returns the focused window. |
| `void get_layout_direction()` | Returns layout direction and text writing direction. |
| `void get_output_max_linear_value()` | Returns the maximum value for linear color components that can be displayed in this window, regardless of SDR or HDR output. Returns [code]1.0[/code] if HDR is not enabled or not s |
| `void get_position_with_decorations()` | Returns the window's position including its border. [b]Note:[/b] If [member visible] is [code]false[/code], this method returns the same value as [member position]. |
| `void get_size_with_decorations()` | Returns the window's size including its border. [b]Note:[/b] If [member visible] is [code]false[/code], this method returns the same value as [member size]. |
| `void get_theme_color(name: StringName, theme_type: StringName = &"")` | Returns a [Color] from the first matching [Theme] in the tree if that [Theme] has a color item with the specified [param name] and [param theme_type]. See [method Control.get_theme |
| `void get_theme_constant(name: StringName, theme_type: StringName = &"")` | Returns a constant from the first matching [Theme] in the tree if that [Theme] has a constant item with the specified [param name] and [param theme_type]. See [method Control.get_t |
| `void get_theme_default_base_scale()` | Returns the default base scale value from the first matching [Theme] in the tree if that [Theme] has a valid [member Theme.default_base_scale] value. See [method Control.get_theme_ |
| `void get_theme_default_font()` | Returns the default font from the first matching [Theme] in the tree if that [Theme] has a valid [member Theme.default_font] value. See [method Control.get_theme_color] for details |
| `void get_theme_default_font_size()` | Returns the default font size value from the first matching [Theme] in the tree if that [Theme] has a valid [member Theme.default_font_size] value. See [method Control.get_theme_co |
| `void get_theme_font(name: StringName, theme_type: StringName = &"")` | Returns a [Font] from the first matching [Theme] in the tree if that [Theme] has a font item with the specified [param name] and [param theme_type]. See [method Control.get_theme_c |
| `void get_theme_font_size(name: StringName, theme_type: StringName = &"")` | Returns a font size from the first matching [Theme] in the tree if that [Theme] has a font size item with the specified [param name] and [param theme_type]. See [method Control.get |
| `void get_theme_icon(name: StringName, theme_type: StringName = &"")` | Returns an icon from the first matching [Theme] in the tree if that [Theme] has an icon item with the specified [param name] and [param theme_type]. See [method Control.get_theme_c |
| `void get_theme_sound(name: StringName, theme_type: StringName = &"")` | Returns a sound from the first matching [Theme] in the tree if that [Theme] has a sound item with the specified [param name] and [param theme_type]. See [method Control.get_theme_c |
| `void get_theme_stylebox(name: StringName, theme_type: StringName = &"")` | Returns a [StyleBox] from the first matching [Theme] in the tree if that [Theme] has a stylebox item with the specified [param name] and [param theme_type]. See [method Control.get |
| `void get_window_id()` | Returns the ID of the window. |
| `void grab_focus()` | Causes the window to grab focus, allowing it to receive user input. |
| `void has_focus()` | Returns [code]true[/code] if the window is focused. |
| `void has_theme_color(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a color item with the specified [param name] and [param theme_type]. See [method Control.get_theme_col |
| `void has_theme_color_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme [Color] with the specified [param name] in this [Control] node. See [method add_theme_color_override]. |
| `void has_theme_constant(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a constant item with the specified [param name] and [param theme_type]. See [method Control.get_theme_ |
| `void has_theme_constant_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme constant with the specified [param name] in this [Control] node. See [method add_theme_constant_override]. |
| `void has_theme_font(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a font item with the specified [param name] and [param theme_type]. See [method Control.get_theme_font |
| `void has_theme_font_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme [Font] with the specified [param name] in this [Control] node. See [method add_theme_font_override]. |
| `void has_theme_font_size(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a font size item with the specified [param name] and [param theme_type]. See [method Control.get_theme |
| `void has_theme_font_size_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme font size with the specified [param name] in this [Control] node. See [method add_theme_font_size_override]. |
| `void has_theme_icon(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has an icon item with the specified [param name] and [param theme_type]. See [method Control.get_theme_ico |
| `void has_theme_icon_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme icon with the specified [param name] in this [Control] node. See [method add_theme_icon_override]. |
| `void has_theme_sound(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a sound item with the specified [param name] and [param theme_type]. See [method Control.get_theme_sou |
| `void has_theme_sound_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme sound with the specified [param name] in this [Control] node. See [method add_theme_sound_override]. |
| `void has_theme_stylebox(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a stylebox item with the specified [param name] and [param theme_type]. See [method Control.get_theme_ |
| `void has_theme_stylebox_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme [StyleBox] with the specified [param name] in this [Control] node. See [method add_theme_stylebox_override]. |
| `void hide()` | Hides the window. This is not the same as minimized state. Hidden window can't be interacted with and needs to be made visible with [method show]. |
| `void is_embedded()` | Returns [code]true[/code] if the window is currently embedded in another window. |
| `void is_layout_rtl()` | Returns [code]true[/code] if the layout is right-to-left. |
| `void is_maximize_allowed()` | Returns [code]true[/code] if the window can be maximized (the maximize button is enabled). |
| `void is_using_font_oversampling()` | Returns [code]true[/code] if font oversampling is enabled. See [method set_use_font_oversampling]. |
| `void move_to_center()` | Centers the window in the current screen. If the window is embedded, it is centered in the embedder [Viewport] instead. |
| `void move_to_foreground()` | Causes the window to grab focus, allowing it to receive user input. |
| `void popup(rect: Rect2i = Rect2i(0, 0, 0, 0))` | Shows the [Window] and makes it transient (see [member transient]). If [param rect] is provided, it will be set as the [Window]'s size. Fails if called on the main window. If [memb |
| `void popup_centered(minsize: Vector2i = Vector2i(0, 0))` | Popups the [Window] at the center of the current screen, with optionally given minimum size. If the [Window] is embedded, it will be centered in the parent [Viewport] instead. [b]N |
| `void popup_centered_clamped(minsize: Vector2i = Vector2i(0, 0), fallback_ratio: float = 0.75)` | Popups the [Window] centered inside its parent [Window]. [param fallback_ratio] determines the maximum size of the [Window], in relation to its parent. [b]Note:[/b] Calling it with |
| `void popup_centered_ratio(ratio: float = 0.8)` | If [Window] is embedded, popups the [Window] centered inside its embedder and sets its size as a [param ratio] of embedder's size. If [Window] is a native window, popups the [Windo |
| `void popup_exclusive(from_node: Node, rect: Rect2i = Rect2i(0, 0, 0, 0))` | Attempts to parent this dialog to the last exclusive window relative to [param from_node], and then calls [method Window.popup] on it. The dialog must have no current parent, other |
| `void popup_exclusive_centered(from_node: Node, minsize: Vector2i = Vector2i(0, 0))` | Attempts to parent this dialog to the last exclusive window relative to [param from_node], and then calls [method Window.popup_centered] on it. The dialog must have no current pare |
| `void popup_exclusive_centered_clamped(from_node: Node, minsize: Vector2i = Vector2i(0, 0), fallback_ratio: float = 0.75)` | Attempts to parent this dialog to the last exclusive window relative to [param from_node], and then calls [method Window.popup_centered_clamped] on it. The dialog must have no curr |
| `void popup_exclusive_centered_ratio(from_node: Node, ratio: float = 0.8)` | Attempts to parent this dialog to the last exclusive window relative to [param from_node], and then calls [method Window.popup_centered_ratio] on it. The dialog must have no curren |
| `void popup_exclusive_on_parent(from_node: Node, parent_rect: Rect2i)` | Attempts to parent this dialog to the last exclusive window relative to [param from_node], and then calls [method Window.popup_on_parent] on it. The dialog must have no current par |
| `void popup_on_parent(parent_rect: Rect2i)` | Popups the [Window] with a position shifted by parent [Window]'s position. If the [Window] is embedded, has the same effect as [method popup]. |
| `void remove_theme_color_override(name: StringName)` | Removes a local override for a theme [Color] with the specified [param name] previously added by [method add_theme_color_override] or via the Inspector dock. |
| `void remove_theme_constant_override(name: StringName)` | Removes a local override for a theme constant with the specified [param name] previously added by [method add_theme_constant_override] or via the Inspector dock. |
| `void remove_theme_font_override(name: StringName)` | Removes a local override for a theme [Font] with the specified [param name] previously added by [method add_theme_font_override] or via the Inspector dock. |
| `void remove_theme_font_size_override(name: StringName)` | Removes a local override for a theme font size with the specified [param name] previously added by [method add_theme_font_size_override] or via the Inspector dock. |
| `void remove_theme_icon_override(name: StringName)` | Removes a local override for a theme icon with the specified [param name] previously added by [method add_theme_icon_override] or via the Inspector dock. |
| `void remove_theme_sound_override(name: StringName)` | Removes a local override for a theme sound with the specified [param name] previously added by [method add_theme_sound_override] or via the Inspector dock. |
| `void remove_theme_stylebox_override(name: StringName)` | Removes a local override for a theme [StyleBox] with the specified [param name] previously added by [method add_theme_stylebox_override] or via the Inspector dock. |
| `void request_attention()` | Tells the OS that the [Window] needs an attention. This makes the window stand out in some way depending on the system, e.g. it might blink on the task bar. |
| `void reset_size()` | Resets the size to the minimum size, which is the max of [member min_size] and (if [member wrap_controls] is enabled) [method get_contents_minimum_size]. This is equivalent to call |
| `void set_flag(flag: int, enabled: bool)` | Sets a specified window flag. |
| `void set_ime_active(active: bool)` | If [param active] is [code]true[/code], enables system's native IME (Input Method Editor). |
| `void set_ime_position(position: Vector2i)` | Moves IME to the given position. |
| `void set_ime_rect(rect: Rect2i)` | Sets a rectangle which should not be obstructed by the [url=https://en.wikipedia.org/wiki/Input_method]Input Method Editor[/url] popup. [b]Note:[/b] This method is implemented only |
| `void set_layout_direction(direction: int)` | Sets layout direction and text writing direction. Right-to-left layouts are necessary for certain languages (e.g. Arabic and Hebrew). |
| `void set_taskbar_progress_state(state: int)` | Sets the type and state of the progress bar on the taskbar/dock icon of the [Window]. See [enum DisplayServer.ProgressState] for possible values and how each mode behaves. [b]Note: |
| `void set_taskbar_progress_value(value: float)` | Creates a progress bar on the taskbar/dock icon of the [Window] if it does not exist, sets the progress of the icon. [param value] acts as a relative percentage value, ranges from  |
| `void set_unparent_when_invisible(unparent: bool)` | If [param unparent] is [code]true[/code], the window is automatically unparented when going invisible. [b]Note:[/b] Make sure to keep a reference to the node, otherwise it will be  |
| `void set_use_font_oversampling(enable: bool)` | Enables font oversampling. This makes fonts look better when they are scaled up. |
| `void show()` | Makes the [Window] appear. This enables interactions with the [Window] and doesn't change any of its property other than visibility (unlike e.g. [method popup]). |
| `void start_drag()` | Starts an interactive drag operation on the window, using the current mouse position. Call this method when handling a mouse button being pressed to simulate a pressed event on the |
| `void start_resize(edge: int)` | Starts an interactive resize operation on the window, using the current mouse position. Call this method when handling a mouse button being pressed to simulate a pressed event on t |

## Control
Inherits: `CanvasItem`

Base class for all GUI controls. Adapts its position and size based on its parent control.

| Signature | Notes |
|---|---|
| `void _accessibility_get_contextual_info()` | Return the description of the keyboard shortcuts and other contextual help for this control. |
| `void _can_drop_data(at_position: Vector2, data: Variant)` | Godot calls this method to test if [param data] from a control's [method _get_drag_data] can be dropped at [param at_position]. [param at_position] is local to this control. This m |
| `void _drop_data(at_position: Vector2, data: Variant)` | Godot calls this method to pass you the [param data] from a control's [method _get_drag_data] result. Godot first calls [method _can_drop_data] to test if [param data] is allowed t |
| `void _get_accessibility_container_name(node: Node)` | Override this method to return a human-readable description of the position of the child [param node] in the custom container, added to the [member accessibility_name]. |
| `void _get_cursor_shape(at_position: Vector2)` | Virtual method to be implemented by the user. Returns the cursor shape for the position [param at_position] in the control's local coordinates, which will typically be used while h |
| `void _get_drag_data(at_position: Vector2)` | Godot calls this method to get data that can be dragged and dropped onto controls that expect drop data. Returns [code]null[/code] if there is no data to drag. Controls that want t |
| `void _get_maximum_size()` | Virtual method to be implemented by the user. Returns the maximum size for this control. Alternative to [member custom_maximum_size] for controlling maximum size via code. The actu |
| `void _get_minimum_size()` | Virtual method to be implemented by the user. Returns the minimum size for this control. Alternative to [member custom_minimum_size] for controlling minimum size via code. The actu |
| `void _get_tooltip(at_position: Vector2)` | Virtual method to be implemented by the user. Returns the tooltip text for the position [param at_position] in the control's local coordinates, which will typically appear when the |
| `void _get_tooltip_auto_translate_mode_at(at_position: Vector2)` | Return the auto-translation mode at the given [param at_position]. If not implemented, the [member tooltip_auto_translate_mode] property will be used instead. |
| `void _gui_input(event: InputEvent)` | Virtual method to be implemented by the user. Override this method to handle and accept inputs on UI elements. See also [method accept_event]. [b]Example:[/b] Click on the control  |
| `void _has_point(point: Vector2)` | Virtual method to be implemented by the user. Returns whether the given [param point] is inside this control. If not overridden, default behavior is checking if the point is within |
| `void _make_custom_tooltip(for_text: String)` | Virtual method to be implemented by the user. Returns a [Control] node that should be used as a tooltip instead of the default one. [param for_text] is the return value of [method  |
| `void _structured_text_parser(args: Array, text: String)` | User defined BiDi algorithm override function. Returns an [Array] of [Vector3i] text ranges and text base directions, in the left-to-right order. Ranges should cover full source [p |
| `void accept_event()` | Marks an input event as handled. Once you accept an input event, it stops propagating, even to nodes listening to [method Node._unhandled_input] or [method Node._unhandled_key_inpu |
| `void accessibility_drag()` | Starts drag-and-drop operation without using a mouse. |
| `void accessibility_drop()` | Ends drag-and-drop operation without using a mouse. |
| `void add_theme_color_override(name: StringName, color: Color)` | Creates a local override for a theme [Color] with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be r |
| `void add_theme_constant_override(name: StringName, constant: int)` | Creates a local override for a theme constant with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be  |
| `void add_theme_font_override(name: StringName, font: Font)` | Creates a local override for a theme [Font] with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be re |
| `void add_theme_font_size_override(name: StringName, font_size: int)` | Creates a local override for a theme font size with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be |
| `void add_theme_icon_override(name: StringName, texture: Texture2D)` | Creates a local override for a theme icon with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be remo |
| `void add_theme_sound_override(name: StringName, audio: AudioStream)` | Creates a local override for a theme sound with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can be rem |
| `void add_theme_stylebox_override(name: StringName, stylebox: StyleBox)` | Creates a local override for a theme [StyleBox] with the specified [param name]. Local overrides always take precedence when fetching theme items for the control. An override can b |
| `void begin_bulk_theme_override()` | Prevents [code]*_theme_*_override[/code] methods from emitting [constant NOTIFICATION_THEME_CHANGED] until [method end_bulk_theme_override] is called. |
| `void end_bulk_theme_override()` | Ends a bulk theme override update. See [method begin_bulk_theme_override]. |
| `void find_next_valid_focus()` | Finds the next (below in the tree) [Control] that can receive the focus. |
| `void find_prev_valid_focus()` | Finds the previous (above in the tree) [Control] that can receive the focus. |
| `void find_valid_focus_neighbor(side: int)` | Finds the next [Control] that can receive the focus on the specified [enum Side]. [b]Note:[/b] This is different from [method get_focus_neighbor], which returns the path of a speci |
| `void force_drag(data: Variant, preview: Control)` | Forces drag and bypasses [method _get_drag_data] and [method set_drag_preview] by passing [param data] and [param preview]. Drag will start even if the mouse is neither over nor pr |
| `void get_anchor(side: int)` | Returns the anchor for the specified [enum Side]. A getter method for [member anchor_bottom], [member anchor_left], [member anchor_right] and [member anchor_top]. |
| `void get_begin()` | Returns [member offset_left] and [member offset_top]. See also [member position]. |
| `void get_bound_minimum_size()` | Returns the bound value of [method get_combined_minimum_size] by [method get_combined_maximum_size]. This value is the true minimum size of the container, as the maximum size has p |
| `void get_combined_maximum_size()` | Returns the combined maximum size from [member custom_maximum_size] and [method get_maximum_size], as well as the [member custom_maximum_size] of this node's parent if it is a Cont |
| `void get_combined_minimum_size()` | Returns the combined minimum size from [member custom_minimum_size] and [method get_minimum_size]. |
| `void get_combined_pivot_offset()` | Returns the combined value of [member pivot_offset] and [member pivot_offset_ratio], in pixels. The ratio is multiplied by the control's size. |
| `void get_cursor_shape(at_position: Vector2 = Vector2(0, 0))` | Returns the mouse cursor shape for this control when hovered over [param at_position] in local coordinates. For most controls, this is the same as [member mouse_default_cursor_shap |
| `void get_end()` | Returns [member offset_right] and [member offset_bottom]. |
| `void get_focus_mode_with_override()` | Returns the [member focus_mode], but takes the [member focus_behavior_recursive] into account. If [member focus_behavior_recursive] is set to [constant FOCUS_BEHAVIOR_DISABLED], or |
| `void get_focus_neighbor(side: int)` | Returns the focus neighbor for the specified [enum Side]. A getter method for [member focus_neighbor_bottom], [member focus_neighbor_left], [member focus_neighbor_right] and [membe |
| `void get_global_rect()` | Returns the position and size of the control relative to the containing canvas. See [member global_position] and [member size]. [b]Note:[/b] If the node itself or any parent [Canva |
| `void get_maximum_size()` | Returns the maximum size for this control. See [member custom_maximum_size]. |
| `void get_minimum_size()` | Returns the minimum size for this control. See [member custom_minimum_size]. |
| `void get_mouse_filter_with_override()` | Returns the [member mouse_filter], but takes the [member mouse_behavior_recursive] into account. If [member mouse_behavior_recursive] is set to [constant MOUSE_BEHAVIOR_DISABLED],  |
| `void get_offset(offset: int)` | Returns the offset for the specified [enum Side]. A getter method for [member offset_bottom], [member offset_left], [member offset_right] and [member offset_top]. |
| `void get_parent_area_size()` | Returns the width/height occupied in the parent control. |
| `void get_parent_control()` | Returns the parent control node. |
| `void get_rect()` | Returns the position and size of the control in the coordinate system of the containing node. See [member position], [member scale] and [member size]. [b]Note:[/b] If [member rotat |
| `void get_screen_position()` | Returns the position of this [Control] in global screen coordinates (i.e. taking window position into account). Mostly useful for editor plugins. Equivalent to [code]get_screen_tra |
| `void get_theme_color(name: StringName, theme_type: StringName = &"")` | Returns a [Color] from the first matching [Theme] in the tree if that [Theme] has a color item with the specified [param name] and [param theme_type]. If [param theme_type] is omit |
| `void get_theme_constant(name: StringName, theme_type: StringName = &"")` | Returns a constant from the first matching [Theme] in the tree if that [Theme] has a constant item with the specified [param name] and [param theme_type]. See [method get_theme_col |
| `void get_theme_default_base_scale()` | Returns the default base scale value from the first matching [Theme] in the tree if that [Theme] has a valid [member Theme.default_base_scale] value. See [method get_theme_color] f |
| `void get_theme_default_font()` | Returns the default font from the first matching [Theme] in the tree if that [Theme] has a valid [member Theme.default_font] value. See [method get_theme_color] for details. |
| `void get_theme_default_font_size()` | Returns the default font size value from the first matching [Theme] in the tree if that [Theme] has a valid [member Theme.default_font_size] value. See [method get_theme_color] for |
| `void get_theme_font(name: StringName, theme_type: StringName = &"")` | Returns a [Font] from the first matching [Theme] in the tree if that [Theme] has a font item with the specified [param name] and [param theme_type]. See [method get_theme_color] fo |
| `void get_theme_font_size(name: StringName, theme_type: StringName = &"")` | Returns a font size from the first matching [Theme] in the tree if that [Theme] has a font size item with the specified [param name] and [param theme_type]. See [method get_theme_c |
| `void get_theme_icon(name: StringName, theme_type: StringName = &"")` | Returns an icon from the first matching [Theme] in the tree if that [Theme] has an icon item with the specified [param name] and [param theme_type]. See [method get_theme_color] fo |
| `void get_theme_sound(name: StringName, theme_type: StringName = &"")` | Returns a sound from the first matching [Theme] in the tree if that [Theme] has a sound item with the specified [param name] and [param theme_type]. See [method get_theme_color] fo |
| `void get_theme_stylebox(name: StringName, theme_type: StringName = &"")` | Returns a [StyleBox] from the first matching [Theme] in the tree if that [Theme] has a stylebox item with the specified [param name] and [param theme_type]. See [method get_theme_c |
| `void get_tooltip(at_position: Vector2 = Vector2(0, 0))` | Returns the tooltip text for the position [param at_position] in the control's local coordinates, which will typically appear when the cursor is resting over this control. By defau |
| `void grab_click_focus()` | Creates an [InputEventMouseButton] that attempts to click the control. If the event is received, the control gains focus. [codeblocks] [gdscript] func _process(delta): grab_click_f |
| `void grab_focus(hide_focus: bool = false)` | Steal the focus from another control and become the focused control (see [member focus_mode]). If [param hide_focus] is [code]true[/code], the control will not visually show its fo |
| `void has_focus(ignore_hidden_focus: bool = false)` | Returns [code]true[/code] if this is the current focused control. See [member focus_mode]. If [param ignore_hidden_focus] is [code]true[/code], controls that have their focus hidde |
| `void has_theme_color(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a color item with the specified [param name] and [param theme_type]. See [method get_theme_color] for  |
| `void has_theme_color_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme [Color] with the specified [param name] in this [Control] node. See [method add_theme_color_override]. |
| `void has_theme_constant(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a constant item with the specified [param name] and [param theme_type]. See [method get_theme_color] f |
| `void has_theme_constant_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme constant with the specified [param name] in this [Control] node. See [method add_theme_constant_override]. |
| `void has_theme_font(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a font item with the specified [param name] and [param theme_type]. See [method get_theme_color] for d |
| `void has_theme_font_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme [Font] with the specified [param name] in this [Control] node. See [method add_theme_font_override]. |
| `void has_theme_font_size(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a font size item with the specified [param name] and [param theme_type]. See [method get_theme_color]  |
| `void has_theme_font_size_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme font size with the specified [param name] in this [Control] node. See [method add_theme_font_size_override]. |
| `void has_theme_icon(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has an icon item with the specified [param name] and [param theme_type]. See [method get_theme_color] for  |
| `void has_theme_icon_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme icon with the specified [param name] in this [Control] node. See [method add_theme_icon_override]. |
| `void has_theme_sound(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a sound item with the specified [param name] and [param theme_type]. See [method get_theme_color] for  |
| `void has_theme_sound_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme sound with the specified [param name] in this [Control] node. See [method add_theme_sound_override]. |
| `void has_theme_stylebox(name: StringName, theme_type: StringName = &"")` | Returns [code]true[/code] if there is a matching [Theme] in the tree that has a stylebox item with the specified [param name] and [param theme_type]. See [method get_theme_color] f |
| `void has_theme_stylebox_override(name: StringName)` | Returns [code]true[/code] if there is a local override for a theme [StyleBox] with the specified [param name] in this [Control] node. See [method add_theme_stylebox_override]. |
| `void is_drag_successful()` | Returns [code]true[/code] if a drag operation is successful. Alternative to [method Viewport.gui_is_drag_successful]. Best used with [constant Node.NOTIFICATION_DRAG_END]. |
| `void is_layout_rtl()` | Returns [code]true[/code] if the layout is right-to-left. See also [member layout_direction]. |
| `void play_theme_sound(stream: AudioStream)` | Plays the sound from the [param stream] resource non-positionally in the bus specified by the [member ProjectSettings.audio/buses/gui_theme_bus] project setting. Typically, the [pa |
| `void release_focus()` | Give up the focus. No other control will be able to receive input. |
| `void remove_theme_color_override(name: StringName)` | Removes a local override for a theme [Color] with the specified [param name] previously added by [method add_theme_color_override] or via the Inspector dock. |
| `void remove_theme_constant_override(name: StringName)` | Removes a local override for a theme constant with the specified [param name] previously added by [method add_theme_constant_override] or via the Inspector dock. |
| `void remove_theme_font_override(name: StringName)` | Removes a local override for a theme [Font] with the specified [param name] previously added by [method add_theme_font_override] or via the Inspector dock. |
| `void remove_theme_font_size_override(name: StringName)` | Removes a local override for a theme font size with the specified [param name] previously added by [method add_theme_font_size_override] or via the Inspector dock. |
| `void remove_theme_icon_override(name: StringName)` | Removes a local override for a theme icon with the specified [param name] previously added by [method add_theme_icon_override] or via the Inspector dock. |
| `void remove_theme_sound_override(name: StringName)` | Removes a local override for a theme sound with the specified [param name] previously added by [method add_theme_sound_override] or via the Inspector dock. |
| `void remove_theme_stylebox_override(name: StringName)` | Removes a local override for a theme [StyleBox] with the specified [param name] previously added by [method add_theme_stylebox_override] or via the Inspector dock. |
| `void reset_size()` | Resets the size to [method get_combined_minimum_size]. This is equivalent to calling [code]set_size(Vector2())[/code] (or any size below the minimum). |
| `void set_anchor(side: int, anchor: float, keep_offset: bool = false, push_opposite_anchor: bool = true)` | Sets the anchor for the specified [enum Side] to [param anchor]. A setter method for [member anchor_bottom], [member anchor_left], [member anchor_right] and [member anchor_top]. If |
| `void set_anchor_and_offset(side: int, anchor: float, offset: float, push_opposite_anchor: bool = false)` | Works the same as [method set_anchor], but instead of [code]keep_offset[/code] argument and automatic update of offset, it allows to set the offset yourself (see [method set_offset |
| `void set_anchors_and_offsets_preset(preset: int, resize_mode: int = 0, margin: int = 0)` | Sets both anchor preset and offset preset. See [method set_anchors_preset] and [method set_offsets_preset]. |
| `void set_anchors_preset(preset: int, keep_offsets: bool = false)` | Sets the anchors to a [param preset] from [enum Control.LayoutPreset] enum. This is the code equivalent to using the Layout menu in the 2D editor. If [param keep_offsets] is [code] |
| `void set_begin(position: Vector2)` | Sets [member offset_left] and [member offset_top] at the same time. Equivalent of changing [member position]. |
| `void set_drag_forwarding(drag_func: Callable, can_drop_func: Callable, drop_func: Callable)` | Sets the given callables to be used instead of the control's own drag-and-drop virtual methods. If a callable is empty, its respective virtual method is used as normal. The argumen |
| `void set_drag_preview(control: Control)` | Shows the given control at the mouse pointer. A good time to call this method is in [method _get_drag_data]. The control must not be in the scene tree. You should not free the cont |
| `void set_end(position: Vector2)` | Sets [member offset_right] and [member offset_bottom] at the same time. |
| `void set_focus_neighbor(side: int, neighbor: NodePath)` | Sets the focus neighbor for the specified [enum Side] to the [Control] at [param neighbor] node path. A setter method for [member focus_neighbor_bottom], [member focus_neighbor_lef |
| `void set_global_position(position: Vector2, keep_offsets: bool = false)` | Sets the [member global_position] to given [param position]. If [param keep_offsets] is [code]true[/code], control's anchors will be updated instead of offsets. |
| `void set_offset(side: int, offset: float)` | Sets the offset for the specified [enum Side] to [param offset]. A setter method for [member offset_bottom], [member offset_left], [member offset_right] and [member offset_top]. |
| `void set_offsets_preset(preset: int, resize_mode: int = 0, margin: int = 0)` | Sets the offsets to a [param preset] from [enum Control.LayoutPreset] enum. This is the code equivalent to using the Layout menu in the 2D editor. Use parameter [param resize_mode] |
| `void set_position(position: Vector2, keep_offsets: bool = false)` | Sets the [member position] to given [param position]. If [param keep_offsets] is [code]true[/code], control's anchors will be updated instead of offsets. |
| `void set_size(size: Vector2, keep_offsets: bool = false)` | Sets the size (see [member size]). If [param keep_offsets] is [code]true[/code], control's anchors will be updated instead of offsets. |
| `void update_maximum_size()` | Invalidates the maximum size cache in this node and in child nodes with [member CanvasItem.top_level] set to [code]false[/code]. Intended to be used with [method get_maximum_size]  |
| `void update_minimum_size()` | Invalidates the minimum size cache in this node and in parent nodes up to top level. Intended to be used with [method get_minimum_size] when the return value is changed. Setting [m |
| `void warp_mouse(position: Vector2)` | Moves the mouse cursor to [param position], relative to [member position] of this [Control]. [b]Note:[/b] [method warp_mouse] is only supported on Windows, macOS and Linux. It has  |

## Label
Inherits: `Control`

A control for displaying plain text.

| Signature | Notes |
|---|---|
| `void get_character_bounds(pos: int)` | Returns the bounding rectangle of the character at position [param pos] in the label's local coordinate system. If the character is a non-visual character or [param pos] is outside |
| `void get_line_count()` | Returns the number of lines of text the Label has. |
| `void get_line_height(line: int = -1)` | Returns the height of the line [param line]. If [param line] is set to [code]-1[/code], returns the biggest line height. If there are no lines, returns font size in pixels. |
| `void get_rendered_font_size()` | Returns the font size that is currently used for rendering. When [member resize_font_to_fit] is enabled, this returns the automatically calculated font size. Otherwise, it returns  |
| `void get_total_character_count()` | Returns the total number of printable characters in the text (excluding spaces and newlines). |
| `void get_visible_line_count()` | Returns the number of lines shown. Useful if the [Label]'s height cannot currently display all lines. |

## RichTextLabel
Inherits: `Control`

A control for displaying text that can contain different font styles, images, and basic formatting.

| Signature | Notes |
|---|---|
| `void add_hr(width: int = 90, height: int = 2, color: Color = Color(1, 1, 1, 1), alignment: int = 1, width_in_percent: bool = true, height_in_percent: bool = false)` | Adds a horizontal rule that can be used to separate content. If [param width_in_percent] is set, [param width] values are percentages of the control width instead of pixels. If [pa |
| `void add_image(image: Texture2D, width: float = 0, height: float = 0, color: Color = Color(1, 1, 1, 1), inline_align: int = 5, region: Rect2 = Rect2(0, 0, 0, 0), key: Variant = null, pad: bool = false, tooltip: String = "", width_unit: int = 0, height_unit: int = 0, alt_text: String = "")` | Adds an image's opening and closing tags to the tag stack, optionally providing a [param width] and [param height] to resize the image, a [param color] to tint the image and a [par |
| `void add_text(text: String)` | Adds raw non-BBCode-parsed text to the tag stack. |
| `void append_text(bbcode: String)` | Parses [param bbcode] and adds tags to the tag stack as needed. [b]Note:[/b] Using this method, you can't close a tag that was opened in a previous [method append_text] call. This  |
| `void clear()` | Clears the tag stack, causing the label to display nothing. [b]Note:[/b] This method does not affect [member text], and its contents will show again if the label is redrawn. Howeve |
| `void deselect()` | Clears the current selection. |
| `void get_character_line(character: int)` | Returns the line number of the character position provided. Line and character numbers are both zero-indexed. [b]Note:[/b] If [member threaded] is enabled, this method returns a va |
| `void get_character_paragraph(character: int)` | Returns the paragraph number of the character position provided. Paragraph and character numbers are both zero-indexed. [b]Note:[/b] If [member threaded] is enabled, this method re |
| `void get_content_height()` | Returns the height of the content. [b]Note:[/b] This method always returns the full content size, and is not affected by [member visible_ratio] and [member visible_characters]. To  |
| `void get_content_width()` | Returns the width of the content. [b]Note:[/b] This method always returns the full content size, and is not affected by [member visible_ratio] and [member visible_characters]. To g |
| `void get_line_count()` | Returns the total number of lines in the text. Wrapped text is counted as multiple lines. [b]Note:[/b] If [member threaded] is enabled, this method returns a value for the loaded p |
| `void get_line_height(line: int)` | Returns the height of the line found at the provided index. [b]Note:[/b] If [member threaded] is enabled, this method returns a value for the loaded part of the document. Use [meth |
| `void get_line_offset(line: int)` | Returns the vertical offset of the line found at the provided index. [b]Note:[/b] If [member threaded] is enabled, this method returns a value for the loaded part of the document.  |
| `void get_line_range(line: int)` | Returns the indexes of the first and last visible characters for the given [param line], as a [Vector2i]. [b]Note:[/b] If [member visible_characters_behavior] is set to [constant T |
| `void get_line_width(line: int)` | Returns the width of the line found at the provided index. [b]Note:[/b] If [member threaded] is enabled, this method returns a value for the loaded part of the document. Use [metho |
| `void get_menu()` | Returns the [PopupMenu] of this [RichTextLabel]. By default, this menu is displayed when right-clicking on the [RichTextLabel]. You can add custom menu items or remove standard one |
| `void get_paragraph_count()` | Returns the total number of paragraphs (newlines or [code]p[/code] tags in the tag stack's text tags). Considers wrapped text as one paragraph. |
| `void get_paragraph_offset(paragraph: int)` | Returns the vertical offset of the paragraph found at the provided index. [b]Note:[/b] If [member threaded] is enabled, this method returns a value for the loaded part of the docum |
| `void get_parsed_text()` | Returns the text without BBCode mark-up. |
| `void get_rendered_font_size()` | Returns the font size that is currently used for rendering. When [member resize_font_to_fit] is enabled, this returns the automatically calculated font size. Otherwise, it returns  |
| `void get_selected_text()` | Returns the current selection text. Does not include BBCodes. |
| `void get_selection_from()` | Returns the current selection's first character index if a selection is active, [code]-1[/code] otherwise. Does not include BBCodes. |
| `void get_selection_line_offset()` | Returns the current selection's vertical line offset if a selection is active, [code]-1.0[/code] otherwise. |
| `void get_selection_to()` | Returns the current selection's last character index if a selection is active, [code]-1[/code] otherwise. Does not include BBCodes. |
| `void get_total_character_count()` | Returns the total number of characters from text tags. Does not include BBCodes. |
| `void get_v_scroll_bar()` | Returns the vertical scrollbar. [b]Warning:[/b] This is a required internal node, removing and freeing it may cause a crash. If you wish to hide it or any of its children, use thei |
| `void get_visible_content_rect()` | Returns the bounding rectangle of the visible content. [b]Note:[/b] This method returns a correct value only after the label has been drawn. [codeblocks] [gdscript] extends RichTex |
| `void get_visible_line_count()` | Returns the number of visible lines. [b]Note:[/b] This method returns a correct value only after the label has been drawn. [b]Note:[/b] If [member threaded] is enabled, this method |
| `void get_visible_paragraph_count()` | Returns the number of visible paragraphs. A paragraph is considered visible if at least one of its lines is visible. [b]Note:[/b] This method returns a correct value only after the |
| `void install_effect(effect: Variant)` | Installs a custom effect. This can also be done in the Inspector through the [member custom_effects] property. [param effect] should be a valid [RichTextEffect]. [b]Example:[/b] Wi |
| `void invalidate_paragraph(paragraph: int)` | Invalidates [param paragraph] and all subsequent paragraphs cache. |
| `void is_finished()` | If [member threaded] is enabled, returns [code]true[/code] if the background thread has finished text processing, otherwise always returns [code]true[/code]. |
| `void is_menu_visible()` | Returns whether the menu is visible. Use this instead of [code]get_menu().visible[/code] to improve performance (so the creation of the menu is avoided). |
| `void is_ready()` | If [member threaded] is enabled, returns [code]true[/code] if the background thread has finished text processing, otherwise always returns [code]true[/code]. |
| `void menu_option(option: int)` | Executes a given action as defined in the [enum MenuItems] enum. |
| `void newline()` | Adds a newline tag to the tag stack. |
| `void parse_bbcode(bbcode: String)` | The assignment version of [method append_text]. Clears the tag stack and inserts the new content. |
| `void parse_expressions_for_values(expressions: PackedStringArray)` | Parses BBCode parameter [param expressions] into a dictionary. |
| `void pop()` | Terminates the current tag. Use after [code]push_*[/code] methods to close BBCodes manually. Does not need to follow [code]add_*[/code] methods. |
| `void pop_all()` | Terminates all tags opened by [code]push_*[/code] methods. |
| `void pop_context()` | Terminates tags opened after the last [method push_context] call (including context marker), or all tags if there's no context marker on the stack. |
| `void push_bgcolor(bgcolor: Color)` | Adds a [code skip-lint][bgcolor][/code] tag to the tag stack. [b]Note:[/b] The background color has padding applied by default, which is controlled using [theme_item text_highlight |
| `void push_bold()` | Adds a [code skip-lint][font][/code] tag with a bold font to the tag stack. This is the same as adding a [code skip-lint][b][/code] tag if not currently in a [code skip-lint][i][/c |
| `void push_bold_italics()` | Adds a [code skip-lint][font][/code] tag with a bold italics font to the tag stack. |
| `void push_cell()` | Adds a [code skip-lint][cell][/code] tag to the tag stack. Must be inside a [code skip-lint][table][/code] tag. See [method push_table] for details. Use [method set_table_column_ex |
| `void push_color(color: Color)` | Adds a [code skip-lint][color][/code] tag to the tag stack. |
| `void push_context()` | Adds a context marker to the tag stack. See [method pop_context]. |
| `void push_customfx(effect: RichTextEffect, env: Dictionary)` | Adds a custom effect tag to the tag stack. The effect does not need to be in [member custom_effects]. The environment is directly passed to the effect. |
| `void push_dropcap(string: String, font: Font, size: int, dropcap_margins: Rect2 = Rect2(0, 0, 0, 0), color: Color = Color(1, 1, 1, 1), outline_size: int = 0, outline_color: Color = Color(0, 0, 0, 0))` | Adds a [code skip-lint][dropcap][/code] tag to the tag stack. Drop cap (dropped capital) is a decorative element at the beginning of a paragraph that is larger than the rest of the |
| `void push_fgcolor(fgcolor: Color)` | Adds a [code skip-lint][fgcolor][/code] tag to the tag stack. [b]Note:[/b] The foreground color has padding applied by default, which is controlled using [theme_item text_highlight |
| `void push_font(font: Font, font_size: int = 0)` | Adds a [code skip-lint][font][/code] tag to the tag stack. Overrides default fonts for its duration. Passing [code]0[/code] to [param font_size] will use the existing default font  |
| `void push_font_size(font_size: int)` | Adds a [code skip-lint][font_size][/code] tag to the tag stack. Overrides default font size for its duration. |
| `void push_hint(description: String)` | Adds a [code skip-lint][hint][/code] tag to the tag stack. Same as BBCode [code skip-lint][hint=something]{text}[/hint][/code]. |
| `void push_indent(level: int)` | Adds an [code skip-lint][indent][/code] tag to the tag stack. Multiplies [param level] by current [member tab_size] to determine new margin length. |
| `void push_italics()` | Adds a [code skip-lint][font][/code] tag with an italics font to the tag stack. This is the same as adding an [code skip-lint][i][/code] tag if not currently in a [code skip-lint][ |
| `void push_language(language: String)` | Adds language code used for text shaping algorithm and Open-Type font features. |
| `void push_list(level: int, type: int, capitalize: bool, bullet: String = "•")` | Adds [code skip-lint][ol][/code] or [code skip-lint][ul][/code] tag to the tag stack. Multiplies [param level] by current [member tab_size] to determine new margin length. |
| `void push_meta(data: Variant, underline_mode: int = 1, tooltip: String = "")` | Adds a meta tag to the tag stack. Similar to the BBCode [code skip-lint][url=something]{text}[/url][/code], but supports non-[String] metadata types. If [member meta_underlined] is |
| `void push_mono()` | Adds a [code skip-lint][font][/code] tag with a monospace font to the tag stack. |
| `void push_normal()` | Adds a [code skip-lint][font][/code] tag with a normal font to the tag stack. |
| `void push_outline_color(color: Color)` | Adds a [code skip-lint][outline_color][/code] tag to the tag stack. Adds text outline for its duration. |
| `void push_outline_size(outline_size: int)` | Adds a [code skip-lint][outline_size][/code] tag to the tag stack. Overrides default text outline size for its duration. |
| `void push_paragraph(alignment: int, base_direction: int = 0, language: String = "", st_parser: int = 0, justification_flags: int = 163, tab_stops: PackedFloat32Array = PackedFloat32Array())` | Adds a [code skip-lint][p][/code] tag to the tag stack. |
| `void push_strikethrough(color: Color = Color(0, 0, 0, 0))` | Adds a [code skip-lint][s][/code] tag to the tag stack. If [param color]'s alpha value is [code]0.0[/code], the current font's color with its alpha multiplied by [theme_item strike |
| `void push_table(columns: int, inline_align: int = 0, align_to_row: int = -1, name: String = "")` | Adds a [code skip-lint][table=columns,inline_align][/code] tag to the tag stack. Use [method set_table_column_expand] to set column expansion ratio. Use [method push_cell] to add c |
| `void push_underline(color: Color = Color(0, 0, 0, 0))` | Adds a [code skip-lint][u][/code] tag to the tag stack. If [param color]'s alpha value is [code]0.0[/code], the current font's color with its alpha multiplied by [theme_item underl |
| `void reload_effects()` | Reloads custom effects. Useful when [member custom_effects] is modified manually. |
| `void remove_paragraph(paragraph: int, no_invalidate: bool = false)` | Removes a paragraph of content from the label. Returns [code]true[/code] if the paragraph exists. The [param paragraph] argument is the index of the paragraph to remove, it can tak |
| `void scroll_to_line(line: int)` | Scrolls the window's top line to match [param line]. |
| `void scroll_to_paragraph(paragraph: int)` | Scrolls the window's top line to match the first line of the [param paragraph]. |
| `void scroll_to_selection()` | Scrolls to the beginning of the current selection. |
| `void select_all()` | Selects all the text. If [member selection_enabled] is [code]false[/code], no selection occurs. |
| `void set_cell_border_color(color: Color)` | Sets the color of a table cell's border. |
| `void set_cell_padding(padding: Rect2)` | Sets inner padding of a table cell. |
| `void set_cell_row_background_color(odd_row_bg: Color, even_row_bg: Color)` | Sets the color of a table cell. Separate colors for alternating rows can be specified. |
| `void set_cell_size_override(min_size: Vector2, max_size: Vector2)` | Sets minimum and maximum size overrides for a table cell. |
| `void set_table_column_expand(column: int, expand: bool, ratio: int = 1, shrink: bool = true)` | Edits the selected column's expansion options. If [param expand] is [code]true[/code], the column expands in proportion to its expansion ratio versus the other columns' ratios. For |
| `void set_table_column_name(column: int, name: String)` | Sets table column name for assistive apps. |
| `void update_image(key: Variant, mask: int, image: Texture2D, width: float = 0, height: float = 0, color: Color = Color(1, 1, 1, 1), inline_align: int = 5, region: Rect2 = Rect2(0, 0, 0, 0), pad: bool = false, tooltip: String = "", width_unit: int = 0, height_unit: int = 0)` | Updates the existing images with the key [param key]. Only properties specified by [param mask] bits are updated. See [method add_image]. |

## Button
Inherits: `BaseButton`

A themed button that can contain text and an icon.

## TextureRect
Inherits: `Control`

A control that displays a texture.

## Panel
Inherits: `Control`

A GUI control that displays a [StyleBox].

## CharacterBody2D
Inherits: `PhysicsBody2D`

A 2D physics body specialized for characters moved by script.

| Signature | Notes |
|---|---|
| `void apply_floor_snap()` | Allows to manually apply a snap to the floor regardless of the body's velocity. This function does nothing when [method is_on_floor] returns [code]true[/code]. |
| `void get_floor_angle(up_direction: Vector2 = Vector2(0, -1))` | Returns the floor's collision angle at the last collision point according to [param up_direction], which is [constant Vector2.UP] by default. This value is always positive and only |
| `void get_floor_normal()` | Returns the collision normal of the floor at the last collision point. Only valid after calling [method move_and_slide] and when [method is_on_floor] returns [code]true[/code]. [b] |
| `void get_last_motion()` | Returns the last motion applied to the [CharacterBody2D] during the last call to [method move_and_slide]. The movement can be split into multiple motions when sliding occurs, and t |
| `void get_last_slide_collision()` | Returns a [KinematicCollision2D] if a collision occurred. The returned value contains information about the latest collision that occurred during the last call to [method move_and_ |
| `void get_platform_velocity()` | Returns the linear velocity of the platform at the last collision point. Only valid after calling [method move_and_slide]. |
| `void get_position_delta()` | Returns the travel (position delta) that occurred during the last call to [method move_and_slide]. |
| `void get_real_velocity()` | Returns the current real velocity since the last call to [method move_and_slide]. For example, when you climb a slope, you will move diagonally even though the velocity is horizont |
| `void get_slide_collision(slide_idx: int)` | Returns a [KinematicCollision2D], which contains information about a collision that occurred during the last call to [method move_and_slide]. Since the body can collide several tim |
| `void get_slide_collision_count()` | Returns the number of times the body collided and changed direction during the last call to [method move_and_slide]. |
| `void get_wall_normal()` | Returns the collision normal of the wall at the last collision point. Only valid after calling [method move_and_slide] and when [method is_on_wall] returns [code]true[/code]. [b]Wa |
| `void is_on_ceiling()` | Returns [code]true[/code] if the body collided with the ceiling on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and [m |
| `void is_on_ceiling_only()` | Returns [code]true[/code] if the body collided only with the ceiling on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] a |
| `void is_on_floor()` | Returns [code]true[/code] if the body collided with the floor on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and [mem |
| `void is_on_floor_only()` | Returns [code]true[/code] if the body collided only with the floor on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and |
| `void is_on_wall()` | Returns [code]true[/code] if the body collided with a wall on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and [member |
| `void is_on_wall_only()` | Returns [code]true[/code] if the body collided only with a wall on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and [m |
| `void move_and_slide()` | Moves the body based on [member velocity]. If the body collides with another, it will slide along the other body (by default only on floor) rather than stop immediately. If the oth |

## CharacterBody3D
Inherits: `PhysicsBody3D`

A 3D physics body specialized for characters moved by script.

| Signature | Notes |
|---|---|
| `void apply_floor_snap()` | Allows to manually apply a snap to the floor regardless of the body's velocity. This function does nothing when [method is_on_floor] returns [code]true[/code]. |
| `void get_floor_angle(up_direction: Vector3 = Vector3(0, 1, 0))` | Returns the floor's collision angle at the last collision point according to [param up_direction], which is [constant Vector3.UP] by default. This value is always positive and only |
| `void get_floor_normal()` | Returns the collision normal of the floor at the last collision point. Only valid after calling [method move_and_slide] and when [method is_on_floor] returns [code]true[/code]. [b] |
| `void get_last_motion()` | Returns the last motion applied to the [CharacterBody3D] during the last call to [method move_and_slide]. The movement can be split into multiple motions when sliding occurs, and t |
| `void get_last_slide_collision()` | Returns a [KinematicCollision3D] if a collision occurred. The returned value contains information about the latest collision that occurred during the last call to [method move_and_ |
| `void get_platform_angular_velocity()` | Returns the angular velocity of the platform at the last collision point. Only valid after calling [method move_and_slide]. |
| `void get_platform_velocity()` | Returns the linear velocity of the platform at the last collision point. Only valid after calling [method move_and_slide]. |
| `void get_position_delta()` | Returns the travel (position delta) that occurred during the last call to [method move_and_slide]. |
| `void get_real_velocity()` | Returns the current real velocity since the last call to [method move_and_slide]. For example, when you climb a slope, you will move diagonally even though the velocity is horizont |
| `void get_slide_collision(slide_idx: int)` | Returns a [KinematicCollision3D], which contains information about a collision that occurred during the last call to [method move_and_slide]. Since the body can collide several tim |
| `void get_slide_collision_count()` | Returns the number of times the body collided and changed direction during the last call to [method move_and_slide]. |
| `void get_wall_normal()` | Returns the collision normal of the wall at the last collision point. Only valid after calling [method move_and_slide] and when [method is_on_wall] returns [code]true[/code]. [b]Wa |
| `void is_on_ceiling()` | Returns [code]true[/code] if the body collided with the ceiling on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and [m |
| `void is_on_ceiling_only()` | Returns [code]true[/code] if the body collided only with the ceiling on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] a |
| `void is_on_floor()` | Returns [code]true[/code] if the body collided with the floor on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and [mem |
| `void is_on_floor_only()` | Returns [code]true[/code] if the body collided only with the floor on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and |
| `void is_on_wall()` | Returns [code]true[/code] if the body collided with a wall on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and [member |
| `void is_on_wall_only()` | Returns [code]true[/code] if the body collided only with a wall on the last call of [method move_and_slide]. Otherwise, returns [code]false[/code]. The [member up_direction] and [m |
| `void move_and_slide()` | Moves the body based on [member velocity]. If the body collides with another, it will slide along the other body rather than stop immediately. If the other body is a [CharacterBody |

## RigidBody2D
Inherits: `PhysicsBody2D`

A 2D physics body that is moved by a physics simulation.

| Signature | Notes |
|---|---|
| `void _integrate_forces(state: PhysicsDirectBodyState2D)` | Called during physics processing, allowing you to read and safely modify the simulation state for the object. By default, it is called before the standard force integration, but th |
| `void add_constant_central_force(force: Vector2)` | Adds a constant directional force without affecting rotation that keeps being applied over time until cleared with [code]constant_force = Vector2(0, 0)[/code]. This is equivalent t |
| `void add_constant_force(force: Vector2, position: Vector2 = Vector2(0, 0))` | Adds a constant positioned force to the body that keeps being applied over time until cleared with [code]constant_force = Vector2(0, 0)[/code]. [param position] is the offset from  |
| `void add_constant_torque(torque: float)` | Adds a constant rotational force without affecting position that keeps being applied over time until cleared with [code]constant_torque = 0[/code]. |
| `void apply_central_force(force: Vector2)` | Applies a directional force without affecting rotation. A force is time dependent and meant to be applied every physics update. This is equivalent to using [method apply_force] at  |
| `void apply_central_impulse(impulse: Vector2 = Vector2(0, 0))` | Applies a directional impulse without affecting rotation. An impulse is time-independent! Applying an impulse every frame would result in a framerate-dependent force. For this reas |
| `void apply_force(force: Vector2, position: Vector2 = Vector2(0, 0))` | Applies a positioned force to the body. A force is time dependent and meant to be applied every physics update. [param position] is the offset from the body origin in global coordi |
| `void apply_impulse(impulse: Vector2, position: Vector2 = Vector2(0, 0))` | Applies a positioned impulse to the body. An impulse is time-independent! Applying an impulse every frame would result in a framerate-dependent force. For this reason, it should on |
| `void apply_torque(torque: float)` | Applies a rotational force without affecting position. A force is time dependent and meant to be applied every physics update. [b]Note:[/b] [member inertia] is required for this to |
| `void apply_torque_impulse(torque: float)` | Applies a rotational impulse to the body without affecting the position. An impulse is time-independent! Applying an impulse every frame would result in a framerate-dependent force |
| `void get_colliding_bodies()` | Returns a list of the bodies colliding with this one. Requires [member contact_monitor] to be set to [code]true[/code] and [member max_contacts_reported] to be set high enough to d |
| `void get_contact_count()` | Returns the number of contacts this body has with other bodies. By default, this returns 0 unless bodies are configured to monitor contacts (see [member contact_monitor]). [b]Note: |
| `void get_velocity_at_local_position(local_position: Vector2)` | Returns the body's velocity at the given relative position. [param local_position] is the offset from the body origin in global coordinates. See also [method get_velocity_at_positi |
| `void get_velocity_at_position(global_point: Vector2)` | Returns the body's velocity at the given global position. This is equivalent to [code]get_velocity_at_local_position(global_point - global_position)[/code]. See also [method get_ve |
| `void set_axis_velocity(axis_velocity: Vector2)` | Sets the body's velocity on the given axis. The velocity in the given vector axis will be set as the given vector length. This is useful for jumping behavior. |

## RigidBody3D
Inherits: `PhysicsBody3D`

A 3D physics body that is moved by a physics simulation.

| Signature | Notes |
|---|---|
| `void _integrate_forces(state: PhysicsDirectBodyState3D)` | Called during physics processing, allowing you to read and safely modify the simulation state for the object. By default, it is called before the standard force integration, but th |
| `void add_constant_central_force(force: Vector3)` | Adds a constant directional force without affecting rotation that keeps being applied over time until cleared with [code]constant_force = Vector3(0, 0, 0)[/code]. This is equivalen |
| `void add_constant_force(force: Vector3, position: Vector3 = Vector3(0, 0, 0))` | Adds a constant positioned force to the body that keeps being applied over time until cleared with [code]constant_force = Vector3(0, 0, 0)[/code]. [param position] is the offset fr |
| `void add_constant_torque(torque: Vector3)` | Adds a constant rotational force without affecting position that keeps being applied over time until cleared with [code]constant_torque = Vector3(0, 0, 0)[/code]. |
| `void apply_central_force(force: Vector3)` | Applies a directional force without affecting rotation. A force is time dependent and meant to be applied every physics update. This is equivalent to using [method apply_force] at  |
| `void apply_central_impulse(impulse: Vector3)` | Applies a directional impulse without affecting rotation. An impulse is time-independent! Applying an impulse every frame would result in a framerate-dependent force. For this reas |
| `void apply_force(force: Vector3, position: Vector3 = Vector3(0, 0, 0))` | Applies a positioned force to the body. A force is time dependent and meant to be applied every physics update. [param position] is the offset from the body origin in global coordi |
| `void apply_impulse(impulse: Vector3, position: Vector3 = Vector3(0, 0, 0))` | Applies a positioned impulse to the body. An impulse is time-independent! Applying an impulse every frame would result in a framerate-dependent force. For this reason, it should on |
| `void apply_torque(torque: Vector3)` | Applies a rotational force without affecting position. A force is time dependent and meant to be applied every physics update. [b]Note:[/b] [member inertia] is required for this to |
| `void apply_torque_impulse(impulse: Vector3)` | Applies a rotational impulse to the body without affecting the position. An impulse is time-independent! Applying an impulse every frame would result in a framerate-dependent force |
| `void get_colliding_bodies()` | Returns a list of the bodies colliding with this one. Requires [member contact_monitor] to be set to [code]true[/code] and [member max_contacts_reported] to be set high enough to d |
| `void get_contact_count()` | Returns the number of contacts this body has with other bodies. By default, this returns 0 unless bodies are configured to monitor contacts (see [member contact_monitor]). [b]Note: |
| `void get_inverse_inertia_tensor()` | Returns the inverse inertia tensor basis. This is used to calculate the angular acceleration resulting from a torque applied to the [RigidBody3D]. |
| `void get_velocity_at_local_position(local_position: Vector3)` | Returns the body's velocity at the given relative position. [param local_position] is the offset from the body origin in global coordinates. See also [method get_velocity_at_positi |
| `void get_velocity_at_position(global_point: Vector3)` | Returns the body's velocity at the given global position. This is equivalent to [code]get_velocity_at_local_position(global_point - global_position)[/code]. See also [method get_ve |
| `void set_axis_velocity(axis_velocity: Vector3)` | Sets an axis velocity. The velocity in the given vector axis will be set as the given vector length. This is useful for jumping behavior. |

## Area2D
Inherits: `CollisionObject2D`

A region of 2D space that detects other [CollisionObject2D]s entering or exiting it.

| Signature | Notes |
|---|---|
| `void get_overlapping_areas()` | Returns a list of intersecting [Area2D]s. The overlapping area's [member CollisionObject2D.collision_layer] must be part of this area's [member CollisionObject2D.collision_mask] in |
| `void get_overlapping_bodies()` | Returns a list of intersecting [PhysicsBody2D]s and [TileMap]s. The overlapping body's [member CollisionObject2D.collision_layer] must be part of this area's [member CollisionObjec |
| `void has_overlapping_areas()` | Returns [code]true[/code] if intersecting any [Area2D]s, otherwise returns [code]false[/code]. The overlapping area's [member CollisionObject2D.collision_layer] must be part of thi |
| `void has_overlapping_bodies()` | Returns [code]true[/code] if intersecting any [PhysicsBody2D]s or [TileMap]s, otherwise returns [code]false[/code]. The overlapping body's [member CollisionObject2D.collision_layer |
| `void overlaps_area(area: Node)` | Returns [code]true[/code] if the given [Area2D] intersects or overlaps this [Area2D], [code]false[/code] otherwise. [b]Note:[/b] The result of this test is not immediate after movi |
| `void overlaps_body(body: Node)` | Returns [code]true[/code] if the given physics body intersects or overlaps this [Area2D], [code]false[/code] otherwise. [b]Note:[/b] The result of this test is not immediate after  |

## Area3D
Inherits: `CollisionObject3D`

A region of 3D space that detects other [CollisionObject3D]s entering or exiting it.

| Signature | Notes |
|---|---|
| `void get_overlapping_areas()` | Returns a list of intersecting [Area3D]s. The overlapping area's [member CollisionObject3D.collision_layer] must be part of this area's [member CollisionObject3D.collision_mask] in |
| `void get_overlapping_bodies()` | Returns a list of intersecting [PhysicsBody3D]s, [SoftBody3D]s, and [GridMap]s. The overlapping body's [member CollisionObject3D.collision_layer] must be part of this area's [membe |
| `void has_overlapping_areas()` | Returns [code]true[/code] if intersecting any [Area3D]s, otherwise returns [code]false[/code]. The overlapping area's [member CollisionObject3D.collision_layer] must be part of thi |
| `void has_overlapping_bodies()` | Returns [code]true[/code] if intersecting any [PhysicsBody3D]s, [SoftBody3D]s, or [GridMap]s, otherwise returns [code]false[/code]. The overlapping body's [member CollisionObject3D |
| `void overlaps_area(area: Node)` | Returns [code]true[/code] if the given [Area3D] intersects or overlaps this [Area3D], [code]false[/code] otherwise. [b]Note:[/b] The result of this test is not immediate after movi |
| `void overlaps_body(body: Node)` | Returns [code]true[/code] if the given physics body intersects or overlaps this [Area3D], [code]false[/code] otherwise. [param body] argument can either be a [PhysicsBody3D], [Soft |

## CollisionShape2D
Inherits: `Node2D`

A node that provides a [Shape2D] to a [CollisionObject2D] parent.

## CollisionShape3D
Inherits: `Node3D`

A node that provides a [Shape3D] to a [CollisionObject3D] parent.

| Signature | Notes |
|---|---|
| `void make_convex_from_siblings()` | Sets the collision shape's shape to the addition of all its convexed [MeshInstance3D] siblings geometry. |
| `void resource_changed(resource: Resource)` | This method does nothing. |

## Sprite2D
Inherits: `Node2D`

General-purpose sprite node.

| Signature | Notes |
|---|---|
| `void get_rect()` | Returns a [Rect2] representing the Sprite2D's boundary in local coordinates. [b]Example:[/b] Detect if the Sprite2D was clicked: [codeblocks] [gdscript] func _input(event): if even |
| `void is_pixel_opaque(pos: Vector2)` | Returns [code]true[/code] if the pixel at the given position is opaque, [code]false[/code] otherwise. Also returns [code]false[/code] if the given position is out of bounds or this |

## AnimatedSprite2D
Inherits: `Node2D`

Sprite node that contains multiple textures as frames to play for animation.

| Signature | Notes |
|---|---|
| `void get_playing_speed()` | Returns the actual playing speed of current animation or [code]0[/code] if not playing. This speed is the [member speed_scale] property multiplied by [code]custom_speed[/code] argu |
| `void is_playing()` | Returns [code]true[/code] if an animation is currently playing (even if [member speed_scale] and/or [code]custom_speed[/code] are [code]0[/code]). |
| `void pause()` | Pauses the currently playing animation. The [member frame] and [member frame_progress] will be kept and calling [method play] or [method play_backwards] without arguments will resu |
| `void play(name: StringName = &"", custom_speed: float = 1.0, from_end: bool = false)` | Plays the animation with key [param name]. If [param custom_speed] is negative and [param from_end] is [code]true[/code], the animation will play backwards (which is equivalent to  |
| `void play_backwards(name: StringName = &"")` | Plays the animation with key [param name] in reverse. This method is a shorthand for [method play] with [code]custom_speed = -1.0[/code] and [code]from_end = true[/code], so see it |
| `void set_frame_and_progress(frame: int, progress: float)` | Sets [member frame] and [member frame_progress] to the given values. Unlike setting [member frame], this method does not reset the [member frame_progress] to [code]0.0[/code] impli |
| `void stop()` | Stops the currently playing animation. The animation position is reset to [code]0[/code] and the [code]custom_speed[/code] is reset to [code]1.0[/code]. See also [method pause]. |

## AnimationPlayer
Inherits: `AnimationMixer`

A node used for animation playback.

| Signature | Notes |
|---|---|
| `void animation_get_next(animation_from: StringName)` | Returns the key of the animation which is queued to play after the [param animation_from] animation. |
| `void animation_set_next(animation_from: StringName, animation_to: StringName)` | Triggers the [param animation_to] animation when the [param animation_from] animation completes. |
| `void clear_queue()` | Clears all queued, unplayed animations. |
| `void get_blend_time(animation_from: StringName, animation_to: StringName)` | Returns the blend time (in seconds) between two animations, referenced by their keys. |
| `void get_method_call_mode()` | Returns the call mode used for "Call Method" tracks. |
| `void get_playing_speed()` | Returns the actual playing speed of current animation or [code]0[/code] if not playing. This speed is the [member speed_scale] property multiplied by [code]custom_speed[/code] argu |
| `void get_process_callback()` | Returns the process notification in which to update animations. |
| `void get_queue()` | Returns a list of the animation keys that are currently queued to play. |
| `void get_root()` | Returns the node which node path references will travel from. |
| `void get_section_end_time()` | Returns the end time of the section currently being played. |
| `void get_section_start_time()` | Returns the start time of the section currently being played. |
| `void has_section()` | Returns [code]true[/code] if an animation is currently playing with a section. |
| `void is_animation_active()` | Returns [code]true[/code] if the an animation is currently active. An animation is active if it was played by calling [method play] and was not finished yet, or was stopped by call |
| `void is_playing()` | Returns [code]true[/code] if an animation is currently playing (even if [member speed_scale] and/or [code]custom_speed[/code] are [code]0[/code]). |
| `void pause()` | Pauses the currently playing animation. The [member current_animation_position] will be kept and calling [method play] or [method play_backwards] without arguments or with the same |
| `void play(name: StringName = &"", custom_blend: float = -1, custom_speed: float = 1.0, from_end: bool = false)` | Plays the animation with key [param name]. Custom blend times and speed can be set. The [param from_end] option only affects when switching to a new animation track, or if the same |
| `void play_backwards(name: StringName = &"", custom_blend: float = -1)` | Plays the animation with key [param name] in reverse. This method is a shorthand for [method play] with [code]custom_speed = -1.0[/code] and [code]from_end = true[/code], so see it |
| `void play_section(name: StringName = &"", start_time: float = -1, end_time: float = -1, custom_blend: float = -1, custom_speed: float = 1.0, from_end: bool = false)` | Plays the animation with key [param name] and the section starting from [param start_time] and ending on [param end_time]. See also [method play]. Setting [param start_time] to a v |
| `void play_section_backwards(name: StringName = &"", start_time: float = -1, end_time: float = -1, custom_blend: float = -1)` | Plays the animation with key [param name] and the section starting from [param start_time] and ending on [param end_time] in reverse. This method is a shorthand for [method play_se |
| `void play_section_with_markers(name: StringName = &"", start_marker: StringName = &"", end_marker: StringName = &"", custom_blend: float = -1, custom_speed: float = 1.0, from_end: bool = false)` | Plays the animation with key [param name] and the section starting from [param start_marker] and ending on [param end_marker]. If the start marker is empty, the section starts from |
| `void play_section_with_markers_backwards(name: StringName = &"", start_marker: StringName = &"", end_marker: StringName = &"", custom_blend: float = -1)` | Plays the animation with key [param name] and the section starting from [param start_marker] and ending on [param end_marker] in reverse. This method is a shorthand for [method pla |
| `void play_with_capture(name: StringName = &"", duration: float = -1.0, custom_blend: float = -1, custom_speed: float = 1.0, from_end: bool = false, trans_type: int = 0, ease_type: int = 0)` | See also [method AnimationMixer.capture]. You can use this method to use more detailed options for capture than those performed by [member playback_auto_capture]. When [member play |
| `void queue(name: StringName)` | Queues an animation for playback once the current animation and all previously queued animations are done. [b]Note:[/b] If a looped animation is currently playing, the queued anima |
| `void reset_section()` | Resets the current section. Does nothing if a section has not been set. |
| `void seek(seconds: float, update: bool = false, update_only: bool = false)` | Seeks the animation to the [param seconds] point in time (in seconds). If [param update] is [code]true[/code], the animation updates too, otherwise it updates at process time. Even |
| `void set_blend_time(animation_from: StringName, animation_to: StringName, sec: float)` | Specifies a blend time (in seconds) between two animations, referenced by their keys. |
| `void set_method_call_mode(mode: int)` | Sets the call mode used for "Call Method" tracks. |
| `void set_process_callback(mode: int)` | Sets the process notification in which to update animations. |
| `void set_root(path: NodePath)` | Sets the node which node path references will travel from. |
| `void set_section(start_time: float = -1, end_time: float = -1)` | Changes the start and end times of the section being played. The current playback position will be clamped within the new section. See also [method play_section]. |
| `void set_section_with_markers(start_marker: StringName = &"", end_marker: StringName = &"")` | Changes the start and end markers of the section being played. The current playback position will be clamped within the new section. See also [method play_section_with_markers]. If |
| `void stop(keep_state: bool = false)` | Stops the currently playing animation. The animation position is reset to [code]0[/code] and the [code]custom_speed[/code] is reset to [code]1.0[/code]. See also [method pause]. If |

## AnimationTree
Inherits: `AnimationMixer`

A node used for advanced animation transitions in an [AnimationPlayer].

| Signature | Notes |
|---|---|
| `void get_process_callback()` | Returns the process notification in which to update animations. |
| `void set_process_callback(mode: int)` | Sets the process notification in which to update animations. |

## Camera2D
Inherits: `Node2D`

Camera node for 2D scenes.

| Signature | Notes |
|---|---|
| `void align()` | Aligns the camera to the tracked node. [b]Note:[/b] Calling [method force_update_scroll] after this method is not required. |
| `void force_update_scroll()` | Forces the camera to update scroll immediately. |
| `void get_drag_margin(margin: int)` | Returns the specified [enum Side]'s margin. See also [member drag_bottom_margin], [member drag_top_margin], [member drag_left_margin], and [member drag_right_margin]. |
| `void get_limit(margin: int)` | Returns the camera limit for the specified [enum Side]. See also [member limit_bottom], [member limit_top], [member limit_left], and [member limit_right]. |
| `void get_screen_center_position()` | Returns the center of the screen from this camera's point of view, in global coordinates. [b]Note:[/b] The exact targeted position of the camera may be different. See [method get_t |
| `void get_screen_rotation()` | Returns the current screen rotation from this camera's point of view. [b]Note:[/b] The screen rotation can be different from [member Node2D.global_rotation] if the camera is rotati |
| `void get_target_position()` | Returns this camera's target position, in global coordinates. [b]Note:[/b] The returned value is not the same as [member Node2D.global_position], as it is affected by the drag prop |
| `void is_current()` | Returns [code]true[/code] if this [Camera2D] is the active camera (see [method Viewport.get_camera_2d]). |
| `void make_current()` | Forces this [Camera2D] to become the current active one. [member enabled] must be [code]true[/code]. |
| `void reset_smoothing()` | Sets the camera's position immediately to its current smoothing destination. This method has no effect if [member position_smoothing_enabled] is [code]false[/code]. |
| `void set_drag_margin(margin: int, drag_margin: float)` | Sets the specified [enum Side]'s margin. See also [member drag_bottom_margin], [member drag_top_margin], [member drag_left_margin], and [member drag_right_margin]. |
| `void set_limit(margin: int, limit: int)` | Sets the camera limit for the specified [enum Side]. See also [member limit_bottom], [member limit_top], [member limit_left], and [member limit_right]. |

## Camera3D
Inherits: `Node3D`

Camera node, displays from a point of view.

| Signature | Notes |
|---|---|
| `void clear_current(enable_next: bool = true)` | If this is the current camera, remove it from being current. If [param enable_next] is [code]true[/code], request to make the next camera current, if any. |
| `void get_camera_projection()` | Returns the projection matrix that this camera uses to render to its associated viewport. The camera must be part of the scene tree to function. |
| `void get_camera_rid()` | Returns the camera's RID from the [RenderingServer]. |
| `void get_camera_transform()` | Returns the transform of the camera plus the vertical ([member v_offset]) and horizontal ([member h_offset]) offsets; and any other adjustments made to the position and orientation |
| `void get_cull_mask_value(layer_number: int)` | Returns whether or not the specified layer of the [member cull_mask] is enabled, given a [param layer_number] between 1 and 20. |
| `void get_frustum()` | Returns the camera's frustum planes in world space units as an array of [Plane]s in the following order: near, far, left, top, right, bottom. Not to be confused with [member frustu |
| `void get_pyramid_shape_rid()` | Returns the RID of a pyramid shape encompassing the camera's view frustum, ignoring the camera's near plane. The tip of the pyramid represents the position of the camera. |
| `void is_position_behind(world_point: Vector3)` | Returns [code]true[/code] if the given position is behind the camera (the blue part of the linked diagram). [url=https://raw.githubusercontent.com/godotengine/godot-docs/master/img |
| `void is_position_in_frustum(world_point: Vector3)` | Returns [code]true[/code] if the given position is inside the camera's frustum (the green part of the linked diagram). [url=https://raw.githubusercontent.com/godotengine/godot-docs |
| `void make_current()` | Makes this camera the current camera for the [Viewport] (see class description). If the camera node is outside the scene tree, it will attempt to become current once it's added. |
| `void project_local_ray_normal(screen_point: Vector2)` | Returns a normal vector from the screen point location directed along the camera. Orthogonal cameras are normalized. Perspective cameras account for perspective, screen width/heigh |
| `void project_position(screen_point: Vector2, z_depth: float)` | Returns the 3D point in world space that maps to the given 2D coordinate in the [Viewport] rectangle on a plane that is the given [param z_depth] distance into the scene away from  |
| `void project_ray_normal(screen_point: Vector2)` | Returns a normal vector in world space, that is the result of projecting a point on the [Viewport] rectangle by the inverse camera projection. This is useful for casting rays in th |
| `void project_ray_origin(screen_point: Vector2)` | Returns a 3D position in world space, that is the result of projecting a point on the [Viewport] rectangle by the inverse camera projection. This is useful for casting rays in the  |
| `void set_cull_mask_value(layer_number: int, value: bool)` | Based on [param value], enables or disables the specified layer in the [member cull_mask], given a [param layer_number] between 1 and 20. |
| `void set_frustum(size: float, offset: Vector2, z_near: float, z_far: float)` | Sets the camera projection to frustum mode (see [constant PROJECTION_FRUSTUM]), by specifying a [param size], an [param offset], and the [param z_near] and [param z_far] clip plane |
| `void set_orthogonal(size: float, z_near: float, z_far: float)` | Sets the camera projection to orthogonal mode (see [constant PROJECTION_ORTHOGONAL]), by specifying a [param size], and the [param z_near] and [param z_far] clip planes in world sp |
| `void set_perspective(fov: float, z_near: float, z_far: float)` | Sets the camera projection to perspective mode (see [constant PROJECTION_PERSPECTIVE]), by specifying a [param fov] (field of view) angle in degrees, and the [param z_near] and [pa |
| `void unproject_position(world_point: Vector3)` | Returns the 2D coordinate in the [Viewport] rectangle that maps to the given 3D point in world space. [b]Note:[/b] When using this to position GUI elements over a 3D viewport, use  |

## Light2D
Inherits: `Node2D`

Casts light in a 2D environment.

| Signature | Notes |
|---|---|
| `void get_height()` | Returns the light's height, which is used in 2D normal mapping. See [member PointLight2D.height] and [member DirectionalLight2D.height]. |
| `void set_height(height: float)` | Sets the light's height, which is used in 2D normal mapping. See [member PointLight2D.height] and [member DirectionalLight2D.height]. |

## Light3D
Inherits: `VisualInstance3D`

Provides a base class for different kinds of light nodes.

| Signature | Notes |
|---|---|
| `void get_correlated_color()` | Returns the [Color] of an idealized blackbody at the given [member light_temperature]. This value is calculated internally based on the [member light_temperature]. This [Color] is  |
| `void get_param(param: int)` | Returns the value of the specified [enum Light3D.Param] parameter. |
| `void set_param(param: int, value: float)` | Sets the value of the specified [enum Light3D.Param] parameter. |

## AudioStreamPlayer
Inherits: `Node`

A node for audio playback.

| Signature | Notes |
|---|---|
| `void get_playback_position()` | Returns the position in the [AudioStream] of the latest sound, in seconds. Returns [code]0.0[/code] if no sounds are playing. [b]Note:[/b] The position is not always accurate, as t |
| `void get_stream_playback()` | Returns the latest [AudioStreamPlayback] of this node, usually the most recently created by [method play]. If no sounds are playing, this method fails and returns an empty playback |
| `void has_stream_playback()` | Returns [code]true[/code] if any sound is active, even if [member stream_paused] is set to [code]true[/code]. See also [member playing] and [method get_stream_playback]. |
| `void play(from_position: float = 0.0)` | Plays a sound from the beginning, or the given [param from_position] in seconds. |
| `void seek(to_position: float)` | Restarts all sounds to be played from the given [param to_position], in seconds. Does nothing if no sounds are playing. |
| `void stop()` | Stops all sounds from this node. |

## AudioStreamPlayer2D
Inherits: `Node2D`

Plays positional sound in 2D space.

| Signature | Notes |
|---|---|
| `void get_playback_position()` | Returns the position in the [AudioStream]. |
| `void get_stream_playback()` | Returns the [AudioStreamPlayback] object associated with this [AudioStreamPlayer2D]. |
| `void has_stream_playback()` | Returns whether the [AudioStreamPlayer] can return the [AudioStreamPlayback] object or not. |
| `void play(from_position: float = 0.0)` | Queues the audio to play on the next physics frame, from the given position [param from_position], in seconds. |
| `void seek(to_position: float)` | Sets the position from which audio will be played, in seconds. |
| `void stop()` | Stops the audio. |

## AudioStreamPlayer3D
Inherits: `Node3D`

Plays positional sound in 3D space.

| Signature | Notes |
|---|---|
| `void get_playback_position()` | Returns the position in the [AudioStream]. |
| `void get_stream_playback()` | Returns the [AudioStreamPlayback] object associated with this [AudioStreamPlayer3D]. |
| `void has_stream_playback()` | Returns whether the [AudioStreamPlayer] can return the [AudioStreamPlayback] object or not. |
| `void play(from_position: float = 0.0)` | Queues the audio to play on the next physics frame, from the given position [param from_position], in seconds. |
| `void seek(to_position: float)` | Sets the position from which audio will be played, in seconds. |
| `void stop()` | Stops the audio. |

## Resource
Inherits: `RefCounted`

Base class for serializable objects.

| Signature | Notes |
|---|---|
| `void _get_rid()` | Override this method to return a custom [RID] when [method get_rid] is called. |
| `void _reset_state()` | For resources that store state in non-exported properties, such as via [method Object._validate_property] or [method Object._get_property_list], this method must be implemented to  |
| `void _set_path_cache(path: String)` | Override this method to execute additional logic after [method set_path_cache] is called on this object. |
| `void _setup_local_to_scene()` | Override this method to customize the newly duplicated resource created from [method PackedScene.instantiate], if the original's [member resource_local_to_scene] is set to [code]tr |
| `void copy_from_resource(resource: Resource)` | Copies the data from [param resource] into this resource. Both resources must share the same class. |
| `void duplicate(deep: bool = false)` | Duplicates this resource, returning a new resource with its [code]export[/code]ed or [constant PROPERTY_USAGE_STORAGE] properties copied from the original. If [param deep] is [code |
| `void duplicate_deep(deep_subresources_mode: int = 1)` | Duplicates this resource, deeply, like [method duplicate] when passing [code]true[/code], with extra control over how subresources are handled. |
| `void emit_changed()` | Emits the [signal changed] signal. This method is called automatically for some built-in resources. [b]Note:[/b] For custom resources, it's recommended to call this method whenever |
| `void generate_scene_unique_id()` | Generates a unique identifier for a resource to be contained inside a [PackedScene], based on the current date, time, and a random value. The returned string is only composed of le |
| `void get_id_for_path(path: String)` | From the internal cache for scene-unique IDs, returns the ID of this resource for the scene at [param path]. If there is no entry, an empty string is returned. Useful to keep scene |
| `void get_local_scene()` | If [member resource_local_to_scene] is set to [code]true[/code] and the resource has been loaded from a [PackedScene] instantiation, returns the root [Node] of the scene where this |
| `void get_rid()` | Returns the [RID] of this resource (or an empty RID). Many resources (such as [Texture2D], [Mesh], and so on) are high-level abstractions of resources stored in a specialized serve |
| `void is_built_in()` | Returns [code]true[/code] if the resource is saved on disk as a part of another resource's file. |
| `void reset_state()` | Makes the resource clear its non-exported properties. See also [method _reset_state]. Useful when implementing a custom resource format by extending [ResourceFormatLoader] and [Res |
| `void set_id_for_path(path: String, id: String)` | In the internal cache for scene-unique IDs, sets the ID of this resource to [param id] for the scene at [param path]. If [param id] is empty, the cache entry for [param path] is cl |
| `void set_path_cache(path: String)` | Sets the resource's path to [param path] without involving the resource cache. Useful for handling [enum ResourceFormatLoader.CacheMode] values when implementing a custom resource  |
| `void setup_local_to_scene()` | Calls [method _setup_local_to_scene]. If [member resource_local_to_scene] is set to [code]true[/code], this method is automatically called from [method PackedScene.instantiate] by  |
| `void take_over_path(path: String)` | Sets the [member resource_path] to [param path], potentially overriding an existing cache entry for this path. Further attempts to load an overridden resource by path will instead  |

## PackedScene
Inherits: `Resource`

An abstraction of a serialized scene.

| Signature | Notes |
|---|---|
| `void can_instantiate()` | Returns [code]true[/code] if the scene file has nodes. |
| `void get_state()` | Returns the [SceneState] representing the scene file contents. |
| `void instantiate(edit_state: int = 0)` | Instantiates the scene's node hierarchy. Triggers child scene instantiation(s). Triggers a [constant Node.NOTIFICATION_SCENE_INSTANTIATED] notification on the root node. |
| `void pack(path: Node)` | Packs the [param path] node, and all owned sub-nodes, into this [PackedScene]. Any existing data will be cleared. See [member Node.owner]. |

## Material
Inherits: `Resource`

Virtual base class for applying visual properties to an object, such as color and roughness.

| Signature | Notes |
|---|---|
| `void _can_do_next_pass()` | Only exposed for the purpose of overriding. You cannot call this function directly. Used internally to determine if [member next_pass] should be shown in the editor or not. |
| `void _can_use_render_priority()` | Only exposed for the purpose of overriding. You cannot call this function directly. Used internally to determine if [member render_priority] should be shown in the editor or not. |
| `void _get_shader_mode()` | Only exposed for the purpose of overriding. You cannot call this function directly. Used internally by various editor tools. |
| `void _get_shader_rid()` | Only exposed for the purpose of overriding. You cannot call this function directly. Used internally by various editor tools. Used to access the RID of the [Material]'s [Shader]. |
| `void create_placeholder()` | Creates a placeholder version of this resource ([PlaceholderMaterial]). |
| `void inspect_native_shader_code()` | Only available when running in the editor. Opens a popup that visualizes the generated shader code, including all variants and internal shader code. See also [method Shader.inspect |

## ShaderMaterial
Inherits: `Material`

A material defined by a custom [Shader] program and the values of its shader parameters.

| Signature | Notes |
|---|---|
| `void get_shader_parameter(param: StringName)` | Returns the current value set for this material of a uniform in the shader. |
| `void set_shader_parameter(param: StringName, value: Variant)` | Changes the value set for this material of a uniform in the shader. [b]Note:[/b] [param param] is case-sensitive and must match the name of the uniform in the code exactly (not the |

## Theme
Inherits: `Resource`

A resource used for styling/skinning [Control]s and [Window]s.

| Signature | Notes |
|---|---|
| `void add_type(theme_type: StringName)` | Adds an empty theme type for every valid data type. [b]Note:[/b] Empty types are not saved with the theme. This method only exists to perform in-memory changes to the resource. Use |
| `void clear()` | Removes all the theme properties defined on the theme resource. |
| `void clear_color(name: StringName, theme_type: StringName)` | Removes the [Color] property defined by [param name] and [param theme_type], if it exists. Fails if it doesn't exist. Use [method has_color] to check for existence. |
| `void clear_constant(name: StringName, theme_type: StringName)` | Removes the constant property defined by [param name] and [param theme_type], if it exists. Fails if it doesn't exist. Use [method has_constant] to check for existence. |
| `void clear_font(name: StringName, theme_type: StringName)` | Removes the [Font] property defined by [param name] and [param theme_type], if it exists. Fails if it doesn't exist. Use [method has_font] to check for existence. |
| `void clear_font_size(name: StringName, theme_type: StringName)` | Removes the font size property defined by [param name] and [param theme_type], if it exists. Fails if it doesn't exist. Use [method has_font_size] to check for existence. |
| `void clear_icon(name: StringName, theme_type: StringName)` | Removes the icon property defined by [param name] and [param theme_type], if it exists. Fails if it doesn't exist. Use [method has_icon] to check for existence. |
| `void clear_sound(name: StringName, theme_type: StringName)` | Removes the sound property defined by [param name] and [param theme_type], if it exists. Fails if it doesn't exist. Use [method has_sound] to check for existence. |
| `void clear_stylebox(name: StringName, theme_type: StringName)` | Removes the [StyleBox] property defined by [param name] and [param theme_type], if it exists. Fails if it doesn't exist. Use [method has_stylebox] to check for existence. |
| `void clear_theme_item(data_type: int, name: StringName, theme_type: StringName)` | Removes the theme property of [param data_type] defined by [param name] and [param theme_type], if it exists. Fails if it doesn't exist. Use [method has_theme_item] to check for ex |
| `void clear_type_variation(theme_type: StringName)` | Unmarks [param theme_type] as being a variation of another theme type. See [method set_type_variation]. |
| `void get_color(name: StringName, theme_type: StringName)` | Returns the [Color] property defined by [param name] and [param theme_type], if it exists. Returns the default color value if the property doesn't exist. Use [method has_color] to  |
| `void get_color_list(theme_type: String)` | Returns a list of names for [Color] properties defined with [param theme_type]. Use [method get_color_type_list] to get a list of possible theme type names. |
| `void get_color_type_list()` | Returns a list of all unique theme type names for [Color] properties. Use [method get_type_list] to get a list of all unique theme types. |
| `void get_constant(name: StringName, theme_type: StringName)` | Returns the constant property defined by [param name] and [param theme_type], if it exists. Returns [code]0[/code] if the property doesn't exist. Use [method has_constant] to check |
| `void get_constant_list(theme_type: String)` | Returns a list of names for constant properties defined with [param theme_type]. Use [method get_constant_type_list] to get a list of possible theme type names. |
| `void get_constant_type_list()` | Returns a list of all unique theme type names for constant properties. Use [method get_type_list] to get a list of all unique theme types. |
| `void get_font(name: StringName, theme_type: StringName)` | Returns the [Font] property defined by [param name] and [param theme_type], if it exists. Returns the default theme font if the property doesn't exist and the default theme font is |
| `void get_font_list(theme_type: String)` | Returns a list of names for [Font] properties defined with [param theme_type]. Use [method get_font_type_list] to get a list of possible theme type names. |
| `void get_font_size(name: StringName, theme_type: StringName)` | Returns the font size property defined by [param name] and [param theme_type], if it exists. Returns the default theme font size if the property doesn't exist and the default theme |
| `void get_font_size_list(theme_type: String)` | Returns a list of names for font size properties defined with [param theme_type]. Use [method get_font_size_type_list] to get a list of possible theme type names. |
| `void get_font_size_type_list()` | Returns a list of all unique theme type names for font size properties. Use [method get_type_list] to get a list of all unique theme types. |
| `void get_font_type_list()` | Returns a list of all unique theme type names for [Font] properties. Use [method get_type_list] to get a list of all unique theme types. |
| `void get_icon(name: StringName, theme_type: StringName)` | Returns the icon property defined by [param name] and [param theme_type], if it exists. Returns the engine fallback icon value if the property doesn't exist (see [member ThemeDB.fa |
| `void get_icon_list(theme_type: String)` | Returns a list of names for icon properties defined with [param theme_type]. Use [method get_icon_type_list] to get a list of possible theme type names. |
| `void get_icon_type_list()` | Returns a list of all unique theme type names for icon properties. Use [method get_type_list] to get a list of all unique theme types. |
| `void get_sound(name: StringName, theme_type: StringName)` | Returns the sound property defined by [param name] and [param theme_type], if it exists. Returns the engine fallback sound value if the property doesn't exist (see [member ThemeDB. |
| `void get_sound_list(theme_type: String)` | Returns a list of names for sound properties defined with [param theme_type]. Use [method get_sound_type_list] to get a list of possible theme type names. |
| `void get_sound_type_list()` | Returns a list of all unique theme type names for sound properties. Use [method get_type_list] to get a list of all unique theme types. |
| `void get_stylebox(name: StringName, theme_type: StringName)` | Returns the [StyleBox] property defined by [param name] and [param theme_type], if it exists. Returns the engine fallback stylebox value if the property doesn't exist (see [member  |
| `void get_stylebox_list(theme_type: String)` | Returns a list of names for [StyleBox] properties defined with [param theme_type]. Use [method get_stylebox_type_list] to get a list of possible theme type names. |
| `void get_stylebox_type_list()` | Returns a list of all unique theme type names for [StyleBox] properties. Use [method get_type_list] to get a list of all unique theme types. |
| `void get_theme_item(data_type: int, name: StringName, theme_type: StringName)` | Returns the theme property of [param data_type] defined by [param name] and [param theme_type], if it exists. Returns the engine fallback value if the property doesn't exist (see [ |
| `void get_theme_item_list(data_type: int, theme_type: String)` | Returns a list of names for properties of [param data_type] defined with [param theme_type]. Use [method get_theme_item_type_list] to get a list of possible theme type names. [b]No |
| `void get_theme_item_type_list(data_type: int)` | Returns a list of all unique theme type names for [param data_type] properties. Use [method get_type_list] to get a list of all unique theme types. [b]Note:[/b] This method is anal |
| `void get_type_list()` | Returns a list of all unique theme type names. Use the appropriate [code]get_*_type_list[/code] method to get a list of unique theme types for a single data type. |
| `void get_type_variation_base(theme_type: StringName)` | Returns the name of the base theme type if [param theme_type] is a valid variation type. Returns an empty string otherwise. |
| `void get_type_variation_list(base_type: StringName)` | Returns a list of all type variations for the given [param base_type]. |
| `void has_color(name: StringName, theme_type: StringName)` | Returns [code]true[/code] if the [Color] property defined by [param name] and [param theme_type] exists. Returns [code]false[/code] if it doesn't exist. Use [method set_color] to d |
| `void has_constant(name: StringName, theme_type: StringName)` | Returns [code]true[/code] if the constant property defined by [param name] and [param theme_type] exists. Returns [code]false[/code] if it doesn't exist. Use [method set_constant]  |
| `void has_default_base_scale()` | Returns [code]true[/code] if [member default_base_scale] has a valid value. Returns [code]false[/code] if it doesn't. The value must be greater than [code]0.0[/code] to be consider |
| `void has_default_font()` | Returns [code]true[/code] if [member default_font] has a valid value. Returns [code]false[/code] if it doesn't. |
| `void has_default_font_size()` | Returns [code]true[/code] if [member default_font_size] has a valid value. Returns [code]false[/code] if it doesn't. The value must be greater than [code]0[/code] to be considered  |
| `void has_font(name: StringName, theme_type: StringName)` | Returns [code]true[/code] if the [Font] property defined by [param name] and [param theme_type] exists, or if the default theme font is set up (see [method has_default_font]). Retu |
| `void has_font_size(name: StringName, theme_type: StringName)` | Returns [code]true[/code] if the font size property defined by [param name] and [param theme_type] exists, or if the default theme font size is set up (see [method has_default_font |
| `void has_icon(name: StringName, theme_type: StringName)` | Returns [code]true[/code] if the icon property defined by [param name] and [param theme_type] exists. Returns [code]false[/code] if it doesn't exist. Use [method set_icon] to defin |
| `void has_sound(name: StringName, theme_type: StringName)` | Returns [code]true[/code] if the sound property defined by [param name] and [param theme_type] exists. Returns [code]false[/code] if it doesn't exist. Use [method set_sound] to def |
| `void has_stylebox(name: StringName, theme_type: StringName)` | Returns [code]true[/code] if the [StyleBox] property defined by [param name] and [param theme_type] exists. Returns [code]false[/code] if it doesn't exist. Use [method set_stylebox |
| `void has_theme_item(data_type: int, name: StringName, theme_type: StringName)` | Returns [code]true[/code] if the theme property of [param data_type] defined by [param name] and [param theme_type] exists. Returns [code]false[/code] if it doesn't exist. Use [met |
| `void is_type_variation(theme_type: StringName, base_type: StringName)` | Returns [code]true[/code] if [param theme_type] is marked as a variation of [param base_type]. |
| `void merge_with(other: Theme)` | Adds missing and overrides existing definitions with values from the [param other] theme resource. [b]Note:[/b] This modifies the current theme. If you want to merge two themes tog |
| `void remove_type(theme_type: StringName)` | Removes the theme type, gracefully discarding defined theme items. If the type is a variation, this information is also erased. If the type is a base for type variations, those var |
| `void rename_color(old_name: StringName, name: StringName, theme_type: StringName)` | Renames the [Color] property defined by [param old_name] and [param theme_type] to [param name], if it exists. Fails if it doesn't exist, or if a similar property with the new name |
| `void rename_constant(old_name: StringName, name: StringName, theme_type: StringName)` | Renames the constant property defined by [param old_name] and [param theme_type] to [param name], if it exists. Fails if it doesn't exist, or if a similar property with the new nam |
| `void rename_font(old_name: StringName, name: StringName, theme_type: StringName)` | Renames the [Font] property defined by [param old_name] and [param theme_type] to [param name], if it exists. Fails if it doesn't exist, or if a similar property with the new name  |
| `void rename_font_size(old_name: StringName, name: StringName, theme_type: StringName)` | Renames the font size property defined by [param old_name] and [param theme_type] to [param name], if it exists. Fails if it doesn't exist, or if a similar property with the new na |
| `void rename_icon(old_name: StringName, name: StringName, theme_type: StringName)` | Renames the icon property defined by [param old_name] and [param theme_type] to [param name], if it exists. Fails if it doesn't exist, or if a similar property with the new name al |
| `void rename_sound(old_name: StringName, name: StringName, theme_type: StringName)` | Renames the sound property defined by [param old_name] and [param theme_type] to [param name], if it exists. Fails if it doesn't exist, or if a similar property with the new name a |
| `void rename_stylebox(old_name: StringName, name: StringName, theme_type: StringName)` | Renames the [StyleBox] property defined by [param old_name] and [param theme_type] to [param name], if it exists. Fails if it doesn't exist, or if a similar property with the new n |
| `void rename_theme_item(data_type: int, old_name: StringName, name: StringName, theme_type: StringName)` | Renames the theme property of [param data_type] defined by [param old_name] and [param theme_type] to [param name], if it exists. Fails if it doesn't exist, or if a similar propert |
| `void rename_type(old_theme_type: StringName, theme_type: StringName)` | Renames the theme type [param old_theme_type] to [param theme_type], if the old type exists and the new one doesn't exist. [b]Note:[/b] Renaming a theme type to an empty name or a  |
| `void set_color(name: StringName, theme_type: StringName, color: Color)` | Creates or changes the value of the [Color] property defined by [param name] and [param theme_type]. Use [method clear_color] to remove the property. |
| `void set_constant(name: StringName, theme_type: StringName, constant: int)` | Creates or changes the value of the constant property defined by [param name] and [param theme_type]. Use [method clear_constant] to remove the property. |
| `void set_font(name: StringName, theme_type: StringName, font: Font)` | Creates or changes the value of the [Font] property defined by [param name] and [param theme_type]. Use [method clear_font] to remove the property. |
| `void set_font_size(name: StringName, theme_type: StringName, font_size: int)` | Creates or changes the value of the font size property defined by [param name] and [param theme_type]. Use [method clear_font_size] to remove the property. |
| `void set_icon(name: StringName, theme_type: StringName, texture: Texture2D)` | Creates or changes the value of the icon property defined by [param name] and [param theme_type]. Use [method clear_icon] to remove the property. |
| `void set_sound(name: StringName, theme_type: StringName, sound: AudioStream)` | Creates or changes the value of the sound property defined by [param name] and [param theme_type]. Use [method clear_sound] to remove the property. |
| `void set_stylebox(name: StringName, theme_type: StringName, texture: StyleBox)` | Creates or changes the value of the [StyleBox] property defined by [param name] and [param theme_type]. Use [method clear_stylebox] to remove the property. |
| `void set_theme_item(data_type: int, name: StringName, theme_type: StringName, value: Variant)` | Creates or changes the value of the theme property of [param data_type] defined by [param name] and [param theme_type]. Use [method clear_theme_item] to remove the property. Fails  |
| `void set_type_variation(theme_type: StringName, base_type: StringName)` | Marks [param theme_type] as a variation of [param base_type]. This adds [param theme_type] as a suggested option for [member Control.theme_type_variation] on a [Control] that is of |

## Input
Inherits: `Object`

A singleton for handling inputs.

| Signature | Notes |
|---|---|
| `void action_press(action: StringName, strength: float = 1.0)` | Simulates pressing the specified input action. The [param strength] can be used for non-boolean actions, it's ranged between [code]0.0[/code] and [code]1.0[/code] representing the  |
| `void action_release(action: StringName)` | Releases the specified input action, if the action is currently pressed. |
| `void add_joy_mapping(mapping: String, update_existing: bool = false)` | Adds a new joypad mapping entry (in SDL format) to the mapping database, and optionally updates the already connected devices. [b]Note:[/b] See [url=https://wiki.libsdl.org/SDL3/SD |
| `void clear_joy_motion_sensors_calibration(device: int)` | Clears the calibration information for the specified joypad's motion sensors, if it has any and if they were calibrated. See [method start_joy_motion_sensors_calibration] for an ex |
| `void flush_buffered_events()` | Sends all buffered input events to the game loop. These events may have been buffered as a result of accumulated input ([member use_accumulated_input]) or agile input flushing ([me |
| `void get_accelerometer()` | Returns the acceleration in m/s² of the device's accelerometer sensor, if the device has one. Otherwise, the method returns [constant Vector3.ZERO]. Note this method returns an emp |
| `void get_action_raw_strength(action: StringName, exact_match: bool = false)` | Returns a value between [code]0.0[/code] and [code]1.0[/code] representing the raw intensity of the given action, ignoring the action's deadzone. In most cases, you should use [met |
| `void get_action_strength(action: StringName, exact_match: bool = false)` | Returns a value between [code]0.0[/code] and [code]1.0[/code] representing the intensity of the given action. In a joypad, for example, the further away the axis (analog sticks or  |
| `void get_axis(negative_action: StringName, positive_action: StringName)` | Returns axis input value by specifying two actions, one negative and one positive. This is a shorthand for writing [code]Input.get_action_strength("positive_action") - Input.get_ac |
| `void get_connected_joypads()` | Returns an [Array] containing the device IDs of all currently connected joypads. [b]Note:[/b] The order of connected joypads can not be guaranteed to be the same after a project an |
| `void get_current_cursor_shape()` | Returns the currently assigned cursor shape. |
| `void get_device_orientation()` | Returns the device's orientation as a [Quaternion], using hardware-level sensor fusion for stable, drift-free results. If the device does not support orientation sensing, the metho |
| `void get_gravity()` | Returns the gravity in m/s² of the device's accelerometer sensor, if the device has one. Otherwise, the method returns [constant Vector3.ZERO]. [b]Note:[/b] This method only works  |
| `void get_gyroscope()` | Returns the rotation rate in rad/s around a device's X, Y, and Z axes of the gyroscope sensor, if the device has one. Otherwise, the method returns [constant Vector3.ZERO]. [b]Note |
| `void get_joy_accelerometer(device: int)` | Returns the acceleration, including the force of gravity, in m/s² of the joypad's accelerometer sensor, if the joypad has one and it's currently enabled. Otherwise, the method retu |
| `void get_joy_axis(device: int, axis: int)` | Returns the current value of the joypad axis at index [param axis]. |
| `void get_joy_gravity(device: int)` | Returns the gravity in m/s² of the joypad's accelerometer sensor, if the joypad has one and it's currently enabled. Otherwise, the method returns [constant Vector3.ZERO]. See also  |
| `void get_joy_guid(device: int)` | Returns an SDL-compatible device GUID on platforms that use gamepad remapping, e.g. [code]030000004c050000c405000000010000[/code]. Returns an empty string if it cannot be found. Go |
| `void get_joy_gyroscope(device: int)` | Returns the rotation rate in rad/s around a joypad's X, Y, and Z axes of the gyroscope sensor, if the joypad has one and it's currently enabled. Otherwise, the method returns [cons |
| `void get_joy_info(device: int)` | Returns a dictionary with extra platform-specific information about the device, e.g. the raw gamepad name from the OS or the Steam Input index. On Windows, Linux, macOS, and iOS, t |
| `void get_joy_motion_sensors_calibration(device: int)` | Returns the calibration information about the specified joypad's motion sensors in the form of a [Dictionary], if it has any and if they have been calibrated, otherwise returns an  |
| `void get_joy_motion_sensors_rate(device: int)` | Returns the joypad's motion sensor rate in Hz, if the joypad has motion sensors and they're currently enabled. See also [method set_joy_motion_sensors_enabled]. [b]Note:[/b] This f |
| `void get_joy_name(device: int)` | Returns the name of the joypad at the specified device index, e.g. [code]PS4 Controller[/code]. Godot uses the [url=https://github.com/gabomdq/SDL_GameControllerDB]SDL game control |
| `void get_joy_num_touchpads(device: int)` | Returns the number of touchpads on the specified joypad, if it has any. Otherwise, the method returns [code]0[/code]. [b]Note:[/b] This feature is only supported on Windows, Linux, |
| `void get_joy_touchpad_finger_position(device: int, finger: int, touchpad: int = 0)` | Returns the position of the specified finger on the specified touchpad on the joypad. The X and Y values, if the specified finger is touching the specified touchpad, are in the ran |
| `void get_joy_touchpad_finger_pressure(device: int, finger: int, touchpad: int = 0)` | Returns the pressure of the specified finger on the specified touchpad on the joypad. The return value, if the specified finger is touching the specified touchpad, is in the range  |
| `void get_joy_touchpad_fingers(device: int, touchpad: int = 0)` | Returns an array of finger IDs that are currently touching the specified touchpad on the joypad. If the joypad doesn't have the specified touchpad or no fingers are currently touch |
| `void get_joy_vibration_duration(device: int)` | Returns the duration of the current vibration effect in seconds. [b]Note:[/b] This method returns the same value that was passed to [method start_joy_vibration], and this value doe |
| `void get_joy_vibration_remaining_duration(device: int)` | Returns the remaining duration of the current vibration effect in seconds. |
| `void get_joy_vibration_strength(device: int)` | Returns the strength of the joypad vibration: x is the strength of the weak motor, and y is the strength of the strong motor. [b]Note:[/b] This method returns the same values that  |
| `void get_last_mouse_screen_velocity()` | Returns the last mouse velocity in screen coordinates. To provide a precise and jitter-free velocity, mouse velocity is only calculated every 0.1s. Therefore, mouse velocity will l |
| `void get_last_mouse_velocity()` | Returns the last mouse velocity. To provide a precise and jitter-free velocity, mouse velocity is only calculated every 0.1s. Therefore, mouse velocity will lag mouse movements. |
| `void get_magnetometer()` | Returns the magnetic field strength in micro-Tesla for all axes of the device's magnetometer sensor, if the device has one. Otherwise, the method returns [constant Vector3.ZERO]. [ |
| `void get_mouse_button_mask()` | Returns mouse buttons as a bitmask. If multiple mouse buttons are pressed at the same time, the bits are added together. Equivalent to [method DisplayServer.mouse_get_button_state] |
| `void get_vector(negative_x: StringName, positive_x: StringName, negative_y: StringName, positive_y: StringName, deadzone: float = -1.0)` | Returns an input vector by specifying four actions for the positive and negative X and Y axes. This method is useful when getting vector input, such as from a joystick, directional |
| `void has_joy_light(device: int)` | Returns [code]true[/code] if the joypad has an LED light that can change colors and/or brightness. See also [method set_joy_light]. [b]Note:[/b] This feature is only supported on W |
| `void has_joy_motion_sensors(device: int)` | Returns [code]true[/code] if the joypad has motion sensors (gyroscope and/or accelerometer). [b]Note:[/b] This feature is only supported on Windows, Linux, macOS, and iOS. |
| `void has_joy_vibration(device: int)` | Returns [code]true[/code] if the joypad supports vibration. See also [method start_joy_vibration]. [b]Note:[/b] For macOS, vibration is only supported in macOS 11 and later. When c |
| `void is_action_just_pressed(action: StringName, exact_match: bool = false)` | Returns [code]true[/code] when the user has [i]started[/i] pressing the action event in the current frame or physics tick. It will only return [code]true[/code] on the frame or tic |
| `void is_action_just_pressed_by_event(action: StringName, event: InputEvent, exact_match: bool = false)` | Returns [code]true[/code] when the user has [i]started[/i] pressing the action event in the current frame or physics tick, and the first event that triggered action press in the cu |
| `void is_action_just_released(action: StringName, exact_match: bool = false)` | Returns [code]true[/code] when the user [i]stops[/i] pressing the action event in the current frame or physics tick. It will only return [code]true[/code] on the frame or tick that |
| `void is_action_just_released_by_event(action: StringName, event: InputEvent, exact_match: bool = false)` | Returns [code]true[/code] when the user [i]stops[/i] pressing the action event in the current frame or physics tick, and the first event that triggered action release in the curren |
| `void is_action_pressed(action: StringName, exact_match: bool = false)` | Returns [code]true[/code] if you are pressing the action event. If [param exact_match] is [code]false[/code], it ignores additional input modifiers for [InputEventKey] and [InputEv |
| `void is_anything_pressed()` | Returns [code]true[/code] if any action, key, joypad button, or mouse button is being pressed. This will also return [code]true[/code] if any action is simulated via code by callin |
| `void is_joy_button_pressed(device: int, button: int)` | Returns [code]true[/code] if you are pressing the joypad button at index [param button]. [b]Note:[/b] If you want to check if a joypad button was just pressed, use Godot's input ac |
| `void is_joy_known(device: int)` | Returns [code]true[/code] if the system knows the specified device. This means that it sets all button and axis indices. Unknown joypads are not expected to match these constants,  |
| `void is_joy_motion_sensors_auto_calibration_enabled(device: int)` | Returns [code]true[/code] if automatic calibration is enabled on the joypad's motion sensors. Automatic calibration is enabled by default. See also [method set_joy_motion_sensors_a |
| `void is_joy_motion_sensors_calibrated(device: int)` | Returns [code]true[/code] if the joypad's motion sensors have been calibrated. See [method start_joy_motion_sensors_calibration] for an example on how to use joypad motion sensors  |
| `void is_joy_motion_sensors_calibrating(device: int)` | Returns [code]true[/code] if the joypad's motion sensors are currently being manually calibrated. See [method start_joy_motion_sensors_calibration] for an example on how to use joy |
| `void is_joy_motion_sensors_enabled(device: int)` | Returns [code]true[/code] if the requested joypad has motion sensors (gyroscope and/or accelerometer) and they are currently enabled. See also [method set_joy_motion_sensors_enable |
| `void is_joy_vibrating(device: int)` | Returns [code]true[/code] if the joypad is still vibrating after a call to [method start_joy_vibration]. Unlike [method get_joy_vibration_strength] and [method get_joy_vibration_du |
| `void is_key_label_pressed(keycode: int)` | Returns [code]true[/code] if you are pressing the key with the [param keycode] printed on it. You can pass a [enum Key] constant or any Unicode character code. [b]Note:[/b] If you  |
| `void is_key_pressed(keycode: int)` | Returns [code]true[/code] if you are pressing the Latin key in the current keyboard layout. You can pass a [enum Key] constant. [method is_key_pressed] is only recommended over [me |
| `void is_mouse_button_pressed(button: int)` | Returns [code]true[/code] if you are pressing the mouse button specified with [enum MouseButton]. [b]Note:[/b] If you want to check if a mouse button was just pressed, use Godot's  |
| `void is_physical_key_pressed(keycode: int)` | Returns [code]true[/code] if you are pressing the key in the physical location on the 101/102-key US QWERTY keyboard. You can pass a [enum Key] constant. [method is_physical_key_pr |
| `void parse_input_event(event: InputEvent)` | Feeds an [InputEvent] to the game. Can be used to artificially trigger input events from code. Also generates [method Node._input] calls. [codeblocks] [gdscript] var cancel_event = |
| `void remove_joy_mapping(guid: String)` | Removes all mappings from the internal database that match the given GUID. All currently connected joypads that use this GUID will become unmapped. On Android, Godot will map to an |
| `void set_accelerometer(value: Vector3)` | Sets the acceleration value of the accelerometer sensor. Can be used for debugging on devices without a hardware sensor, for example in an editor on a PC. [b]Note:[/b] This value c |
| `void set_custom_mouse_cursor(image: Resource, shape: int = 0, hotspot: Vector2 = Vector2(0, 0))` | Sets a custom mouse cursor image, which is only visible inside the game window, for the given mouse [param shape]. The hotspot can also be specified. Passing [code]null[/code] to t |
| `void set_default_cursor_shape(shape: int = 0)` | Sets the default cursor shape to be used in the viewport instead of [constant CURSOR_ARROW]. [b]Note:[/b] If you want to change the default cursor shape for [Control]'s nodes, use  |
| `void set_device_orientation(value: Quaternion)` | Sets the device orientation quaternion. Can be used for debugging on devices without a hardware sensor, for example in an editor on a PC. [b]Note:[/b] This value can be immediately |
| `void set_gravity(value: Vector3)` | Sets the gravity value of the accelerometer sensor. Can be used for debugging on devices without a hardware sensor, for example in an editor on a PC. [b]Note:[/b] This value can be |
| `void set_gyroscope(value: Vector3)` | Sets the value of the rotation rate of the gyroscope sensor. Can be used for debugging on devices without a hardware sensor, for example in an editor on a PC. [b]Note:[/b] This val |
| `void set_joy_light(device: int, color: Color)` | Sets the joypad's LED light, if available, to the specified color. See also [method has_joy_light]. [b]Note:[/b] There is no way to get the color of the light from a joypad. If you |
| `void set_joy_motion_sensors_auto_calibration_enabled(device: int, enable: bool)` | Enables or disables automatic calibration of the joypad's gyroscope. Automatic calibration is enabled by default, so most games don't need to call this or perform any calibration.  |
| `void set_joy_motion_sensors_calibration(device: int, calibration_info: Dictionary)` | Sets the specified joypad's calibration information. See also [method get_joy_motion_sensors_calibration]. See [method start_joy_motion_sensors_calibration] for an example on how t |
| `void set_joy_motion_sensors_enabled(device: int, enable: bool)` | Enables or disables the motion sensors (gyroscope and/or accelerometer), if available, on the specified joypad. While the motion sensors are enabled, the gyroscope is calibrated au |
| `void set_magnetometer(value: Vector3)` | Sets the value of the magnetic field of the magnetometer sensor. Can be used for debugging on devices without a hardware sensor, for example in an editor on a PC. [b]Note:[/b] This |
| `void should_ignore_device(vendor_id: int, product_id: int)` | Queries whether an input device should be ignored or not. Devices can be ignored by setting the environment variable [code]SDL_GAMECONTROLLER_IGNORE_DEVICES[/code]. See [url=https: |
| `void start_joy_motion_sensors_calibration(device: int)` | Starts the process of manually calibrating the specified joypad's gyroscope, if it has one. Once a joypad's gyroscope has been calibrated correctly (e.g. laying still on a table wi |
| `void start_joy_vibration(device: int, weak_magnitude: float, strong_magnitude: float, duration: float = 0)` | Starts vibrating the joypad. See also [method has_joy_vibration] and [method is_joy_vibrating]. Joypads usually come with two rumble motors, a strong and a weak one. [param weak_ma |
| `void stop_joy_motion_sensors_calibration(device: int)` | Stops the manual calibration process of the specified joypad's motion sensors. See [method start_joy_motion_sensors_calibration] for an example on how to use joypad motion sensors  |
| `void stop_joy_vibration(device: int)` | Stops the vibration of the joypad started with [method start_joy_vibration]. |
| `void vibrate_handheld(duration_ms: int = 500, amplitude: float = -1.0)` | Starts vibrating the handheld device for the specified duration in milliseconds. [param amplitude] is the strength of the vibration, as a value between [code]0.0[/code] and [code]1 |
| `void warp_mouse(position: Vector2)` | Sets the mouse position to the specified vector, provided in pixels and relative to an origin at the upper left corner of the currently focused Window Manager game window. Mouse po |

## InputMap
Inherits: `Object`

A singleton that manages all [InputEventAction]s.

| Signature | Notes |
|---|---|
| `void action_add_event(action: StringName, event: InputEvent)` | Adds an [InputEvent] to an action. This [InputEvent] will trigger the action. |
| `void action_erase_event(action: StringName, event: InputEvent)` | Removes an [InputEvent] from an action. |
| `void action_erase_events(action: StringName)` | Removes all events from an action. |
| `void action_get_deadzone(action: StringName)` | Returns a deadzone value for the action. |
| `void action_get_events(action: StringName)` | Returns an array of [InputEvent]s associated with a given action. [b]Note:[/b] When used in the editor (e.g. a tool script or [EditorPlugin]), this method will return events for th |
| `void action_has_event(action: StringName, event: InputEvent)` | Returns [code]true[/code] if the action has the given [InputEvent] associated with it. |
| `void action_set_deadzone(action: StringName, deadzone: float)` | Sets a deadzone value for the action. |
| `void add_action(action: StringName, deadzone: float = 0.2)` | Adds an empty action to the [InputMap] with a configurable [param deadzone]. An [InputEvent] can then be added to this action with [method action_add_event]. |
| `void erase_action(action: StringName)` | Removes an action from the [InputMap]. |
| `void event_is_action(event: InputEvent, action: StringName, exact_match: bool = false)` | Returns [code]true[/code] if the given event is part of an existing action. This method ignores keyboard modifiers if the given [InputEvent] is not pressed (for proper release dete |
| `void get_action_description(action: StringName)` | Returns the human-readable description of the given action. |
| `void get_actions()` | Returns an array of all actions in the [InputMap]. |
| `void has_action(action: StringName)` | Returns [code]true[/code] if the [InputMap] has a registered action with the given name. |
| `void load_from_project_settings()` | Clears all [InputEventAction] in the [InputMap] and load it anew from [ProjectSettings]. |

## InputEvent
Inherits: `Resource`

Abstract base class for input events.

| Signature | Notes |
|---|---|
| `void accumulate(with_event: InputEvent)` | Returns [code]true[/code] if the given input event and this input event can be added together (only for events of type [InputEventMouseMotion]). The given input event's position, g |
| `void as_text()` | Returns a [String] representation of the event. |
| `void get_action_strength(action: StringName, exact_match: bool = false)` | Returns a value between [code]0.0[/code] and [code]1.0[/code] depending on the given action's state. Useful for getting the value of events of type [InputEventJoypadMotion]. If [pa |
| `void is_action(action: StringName, exact_match: bool = false)` | Returns [code]true[/code] if this input event matches a pre-defined action of any type. If [param exact_match] is [code]false[/code], it ignores additional input modifiers for [Inp |
| `void is_action_pressed(action: StringName, allow_echo: bool = false, exact_match: bool = false)` | Returns [code]true[/code] if the given action matches this event and is being pressed (and is not an echo event for [InputEventKey] events, unless [param allow_echo] is [code]true[ |
| `void is_action_released(action: StringName, exact_match: bool = false)` | Returns [code]true[/code] if the given action matches this event and is released (i.e. not pressed). Not relevant for events of type [InputEventMouseMotion] or [InputEventScreenDra |
| `void is_action_type()` | Returns [code]true[/code] if this input event's type is one that can be assigned to an input action: [InputEventKey], [InputEventMouseButton], [InputEventJoypadButton], [InputEvent |
| `void is_canceled()` | Returns [code]true[/code] if this input event has been canceled. |
| `void is_echo()` | Returns [code]true[/code] if this input event is an echo event (only for events of type [InputEventKey]). An echo event is a repeated key event sent when the user is holding down t |
| `void is_match(event: InputEvent, exact_match: bool = true)` | Returns [code]true[/code] if the specified [param event] matches this event. Only valid for action events, which include key ([InputEventKey]), button ([InputEventMouseButton] or [ |
| `void is_pressed()` | Returns [code]true[/code] if this input event is pressed. Not relevant for events of type [InputEventMouseMotion] or [InputEventScreenDrag]. [b]Note:[/b] Due to keyboard ghosting,  |
| `void is_released()` | Returns [code]true[/code] if this input event is released. Not relevant for events of type [InputEventMouseMotion] or [InputEventScreenDrag]. |
| `void xformed_by(xform: Transform2D, local_ofs: Vector2 = Vector2(0, 0))` | Returns a copy of the given input event which has been offset by [param local_ofs] and transformed by [param xform]. Relevant for events of type [InputEventMouseButton], [InputEven |

## InputEventKey
Inherits: `InputEventWithModifiers`

Represents a key on a keyboard being pressed or released.

| Signature | Notes |
|---|---|
| `void as_text_key_label()` | Returns a [String] representation of the event's [member key_label] and modifiers. |
| `void as_text_keycode()` | Returns a [String] representation of the event's [member keycode] and modifiers. |
| `void as_text_location()` | Returns a [String] representation of the event's [member location]. This will be a blank string if the event is not specific to a location. |
| `void as_text_physical_keycode()` | Returns a [String] representation of the event's [member physical_keycode] and modifiers. |
| `void get_key_label_with_modifiers()` | Returns the localized key label combined with modifier keys such as [kbd]Shift[/kbd] or [kbd]Alt[/kbd]. See also [InputEventWithModifiers]. To get a human-readable representation o |
| `void get_keycode_with_modifiers()` | Returns the Latin keycode combined with modifier keys such as [kbd]Shift[/kbd] or [kbd]Alt[/kbd]. See also [InputEventWithModifiers]. To get a human-readable representation of the  |
| `void get_physical_keycode_with_modifiers()` | Returns the physical keycode combined with modifier keys such as [kbd]Shift[/kbd] or [kbd]Alt[/kbd]. See also [InputEventWithModifiers]. To get a human-readable representation of t |

## InputEventMouseButton
Inherits: `InputEventMouse`

Represents a mouse button being pressed or released.

## PhysicsDirectSpaceState2D
Inherits: `Object`

Provides direct access to a physics space in the [PhysicsServer2D].

| Signature | Notes |
|---|---|
| `void cast_motion(parameters: PhysicsShapeQueryParameters2D)` | Checks how far a [Shape2D] can move without colliding. All the parameters for the query, including the shape and the motion, are supplied through a [PhysicsShapeQueryParameters2D]  |
| `void cast_motion_into(parameters: PhysicsShapeQueryParameters2D, result: PhysicsCastMotionResult2D)` | Checks how far a [Shape2D] can move without colliding. All the parameters for the query, including the shape and the motion, are supplied through a [PhysicsShapeQueryParameters2D]  |
| `void collide_shape(parameters: PhysicsShapeQueryParameters2D, max_results: int = 32)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters2D] object, against the space. The resulting array contains a list of points where the shape inters |
| `void collide_shape_into(parameters: PhysicsShapeQueryParameters2D, result: PhysicsCollideShapeResult2D)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters2D] object, against the space. If intersections are found, this method returns [code]true[/code] an |
| `void get_rest_info(parameters: PhysicsShapeQueryParameters2D)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters2D] object, against the space. If it collides with more than one shape, the nearest one is selected |
| `void get_rest_info_into(parameters: PhysicsShapeQueryParameters2D, result: PhysicsGetRestInfoResult2D)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters2D] object, against the space. If the shape collides with one or more shapes, this method returns [ |
| `void intersect_point(parameters: PhysicsPointQueryParameters2D, max_results: int = 32)` | Checks whether a point is inside any solid shape. Position and other parameters are defined through [PhysicsPointQueryParameters2D]. The shapes the point is inside of are returned  |
| `void intersect_point_into(parameters: PhysicsPointQueryParameters2D, result: PhysicsIntersectPointResult2D)` | Checks whether a point is inside any solid shape. Position and other parameters are defined through [PhysicsPointQueryParameters2D]. If one or more shapes overlap the point, this m |
| `void intersect_ray(parameters: PhysicsRayQueryParameters2D)` | Intersects a ray in a given space. Ray position and other parameters are defined through [PhysicsRayQueryParameters2D]. The returned object is a dictionary with the following field |
| `void intersect_ray_into(parameters: PhysicsRayQueryParameters2D, result: PhysicsIntersectRayResult2D)` | Intersects a ray in a given space. Ray position and other parameters are defined through [PhysicsRayQueryParameters2D]. If the ray hits a shape, this method returns [code]true[/cod |
| `void intersect_shape(parameters: PhysicsShapeQueryParameters2D, max_results: int = 32)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters2D] object, against the space. The intersected shapes are returned in an array containing dictionar |
| `void intersect_shape_into(parameters: PhysicsShapeQueryParameters2D, result: PhysicsIntersectShapeResult2D)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters2D] object, against the space. If one or more shapes are found to intersect, this method returns [c |

## PhysicsDirectSpaceState3D
Inherits: `Object`

Provides direct access to a physics space in the [PhysicsServer3D].

| Signature | Notes |
|---|---|
| `void cast_motion(parameters: PhysicsShapeQueryParameters3D)` | Checks how far a [Shape3D] can move without colliding. All the parameters for the query, including the shape and the motion, are supplied through a [PhysicsShapeQueryParameters3D]  |
| `void cast_motion_into(parameters: PhysicsShapeQueryParameters3D, result: PhysicsCastMotionResult3D)` | Checks how far a [Shape3D] can move without colliding. All the parameters for the query, including the shape and the motion, are supplied through a [PhysicsShapeQueryParameters3D]  |
| `void collide_shape(parameters: PhysicsShapeQueryParameters3D, max_results: int = 32)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters3D] object, against the space. The resulting array contains a list of points where the shape inters |
| `void collide_shape_into(parameters: PhysicsShapeQueryParameters3D, result: PhysicsCollideShapeResult3D)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters3D] object, against the space. If intersections are found, this method returns [code]true[/code] an |
| `void get_rest_info(parameters: PhysicsShapeQueryParameters3D)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters3D] object, against the space. If it collides with more than one shape, the nearest one is selected |
| `void get_rest_info_into(parameters: PhysicsShapeQueryParameters3D, result: PhysicsGetRestInfoResult3D)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters3D] object, against the space. If the shape collides with one or more shapes, this method returns [ |
| `void intersect_point(parameters: PhysicsPointQueryParameters3D, max_results: int = 32)` | Checks whether a point is inside any solid shape. Position and other parameters are defined through [PhysicsPointQueryParameters3D]. The shapes the point is inside of are returned  |
| `void intersect_point_into(parameters: PhysicsPointQueryParameters3D, result: PhysicsIntersectPointResult3D)` | Checks whether a point is inside any solid shape. Position and other parameters are defined through [PhysicsPointQueryParameters3D]. If one or more shapes overlap the point, this m |
| `void intersect_ray(parameters: PhysicsRayQueryParameters3D)` | Intersects a ray in a given space. Ray position and other parameters are defined through [PhysicsRayQueryParameters3D]. The returned object is a dictionary with the following field |
| `void intersect_ray_into(parameters: PhysicsRayQueryParameters3D, result: PhysicsIntersectRayResult3D)` | Intersects a ray in a given space. Ray position and other parameters are defined through [PhysicsRayQueryParameters3D]. If the ray hits a shape, this method returns [code]true[/cod |
| `void intersect_shape(parameters: PhysicsShapeQueryParameters3D, max_results: int = 32)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters3D] object, against the space. The intersected shapes are returned in an array containing dictionar |
| `void intersect_shape_into(parameters: PhysicsShapeQueryParameters3D, result: PhysicsIntersectShapeResult3D)` | Checks the intersections of a shape, given through a [PhysicsShapeQueryParameters3D] object, against the space. If one or more shapes are found to intersect, this method returns [c |

## NavigationAgent2D
Inherits: `Node`

A 2D agent used to pathfind to a position while avoiding obstacles.

| Signature | Notes |
|---|---|
| `void distance_to_target()` | Returns the distance to the target position, using the agent's global position. The user must set [member target_position] in order for this to be accurate. |
| `void get_avoidance_layer_value(layer_number: int)` | Returns whether or not the specified layer of the [member avoidance_layers] bitmask is enabled, given a [param layer_number] between 1 and 32. |
| `void get_avoidance_mask_value(mask_number: int)` | Returns whether or not the specified mask of the [member avoidance_mask] bitmask is enabled, given a [param mask_number] between 1 and 32. |
| `void get_current_navigation_path()` | Returns this agent's current path from start to finish in global coordinates. The path only updates when the target position is changed or the agent requires a repath. The path arr |
| `void get_current_navigation_path_index()` | Returns which index the agent is currently on in the navigation path's [PackedVector2Array]. |
| `void get_current_navigation_result()` | Returns the path query result for the path the agent is currently following. |
| `void get_final_position()` | Returns the reachable final position of the current navigation path in global coordinates. This position can change if the agent needs to update the navigation path which makes the |
| `void get_navigation_layer_value(layer_number: int)` | Returns whether or not the specified layer of the [member navigation_layers] bitmask is enabled, given a [param layer_number] between 1 and 32. |
| `void get_navigation_map()` | Returns the [RID] of the navigation map for this NavigationAgent node. This function returns always the map set on the NavigationAgent node and not the map of the abstract agent on |
| `void get_next_path_position()` | Returns the next position in global coordinates that can be moved to, making sure that there are no static objects in the way. If the agent does not have a navigation path, it will |
| `void get_path_length()` | Returns the length of the currently calculated path. The returned value is [code]0.0[/code], if the path is still calculating or no calculation has been requested yet. |
| `void get_rid()` | Returns the [RID] of this agent on the [NavigationServer2D]. |
| `void is_navigation_finished()` | Returns [code]true[/code] if the agent's navigation has finished. If the target is reachable, navigation ends when the target is reached. If the target is unreachable, navigation e |
| `void is_target_reachable()` | Returns [code]true[/code] if [method get_final_position] is within [member target_desired_distance] of the [member target_position]. |
| `void is_target_reached()` | Returns [code]true[/code] if the agent reached the target, i.e. the agent moved within [member target_desired_distance] of the [member target_position]. It may not always be possib |
| `void set_avoidance_layer_value(layer_number: int, value: bool)` | Based on [param value], enables or disables the specified layer in the [member avoidance_layers] bitmask, given a [param layer_number] between 1 and 32. |
| `void set_avoidance_mask_value(mask_number: int, value: bool)` | Based on [param value], enables or disables the specified mask in the [member avoidance_mask] bitmask, given a [param mask_number] between 1 and 32. |
| `void set_navigation_layer_value(layer_number: int, value: bool)` | Based on [param value], enables or disables the specified layer in the [member navigation_layers] bitmask, given a [param layer_number] between 1 and 32. |
| `void set_navigation_map(navigation_map: RID)` | Sets the [RID] of the navigation map this NavigationAgent node should use and also updates the [code]agent[/code] on the NavigationServer. |
| `void set_velocity_forced(velocity: Vector2)` | Replaces the internal velocity in the collision avoidance simulation with [param velocity]. When an agent is teleported to a new position this function should be used in the same f |

## NavigationAgent3D
Inherits: `Node`

A 3D agent used to pathfind to a position while avoiding obstacles.

| Signature | Notes |
|---|---|
| `void distance_to_target()` | Returns the distance to the target position, using the agent's global position. The user must set [member target_position] in order for this to be accurate. |
| `void get_avoidance_layer_value(layer_number: int)` | Returns whether or not the specified layer of the [member avoidance_layers] bitmask is enabled, given a [param layer_number] between 1 and 32. |
| `void get_avoidance_mask_value(mask_number: int)` | Returns whether or not the specified mask of the [member avoidance_mask] bitmask is enabled, given a [param mask_number] between 1 and 32. |
| `void get_current_navigation_path()` | Returns this agent's current path from start to finish in global coordinates. The path only updates when the target position is changed or the agent requires a repath. The path arr |
| `void get_current_navigation_path_index()` | Returns which index the agent is currently on in the navigation path's [PackedVector3Array]. |
| `void get_current_navigation_result()` | Returns the path query result for the path the agent is currently following. |
| `void get_final_position()` | Returns the reachable final position of the current navigation path in global coordinates. This position can change if the agent needs to update the navigation path which makes the |
| `void get_navigation_layer_value(layer_number: int)` | Returns whether or not the specified layer of the [member navigation_layers] bitmask is enabled, given a [param layer_number] between 1 and 32. |
| `void get_navigation_map()` | Returns the [RID] of the navigation map for this NavigationAgent node. This function returns always the map set on the NavigationAgent node and not the map of the abstract agent on |
| `void get_next_path_position()` | Returns the next position in global coordinates that can be moved to, making sure that there are no static objects in the way. If the agent does not have a navigation path, it will |
| `void get_path_length()` | Returns the length of the currently calculated path. The returned value is [code]0.0[/code], if the path is still calculating or no calculation has been requested yet. |
| `void get_rid()` | Returns the [RID] of this agent on the [NavigationServer3D]. |
| `void is_navigation_finished()` | Returns [code]true[/code] if the agent's navigation has finished. If the target is reachable, navigation ends when the target is reached. If the target is unreachable, navigation e |
| `void is_target_reachable()` | Returns [code]true[/code] if [method get_final_position] is within [member target_desired_distance] of the [member target_position]. |
| `void is_target_reached()` | Returns [code]true[/code] if the agent reached the target, i.e. the agent moved within [member target_desired_distance] of the [member target_position]. It may not always be possib |
| `void set_avoidance_layer_value(layer_number: int, value: bool)` | Based on [param value], enables or disables the specified layer in the [member avoidance_layers] bitmask, given a [param layer_number] between 1 and 32. |
| `void set_avoidance_mask_value(mask_number: int, value: bool)` | Based on [param value], enables or disables the specified mask in the [member avoidance_mask] bitmask, given a [param mask_number] between 1 and 32. |
| `void set_navigation_layer_value(layer_number: int, value: bool)` | Based on [param value], enables or disables the specified layer in the [member navigation_layers] bitmask, given a [param layer_number] between 1 and 32. |
| `void set_navigation_map(navigation_map: RID)` | Sets the [RID] of the navigation map this NavigationAgent node should use and also updates the [code]agent[/code] on the NavigationServer. |
| `void set_velocity_forced(velocity: Vector3)` | Replaces the internal velocity in the collision avoidance simulation with [param velocity]. When an agent is teleported to a new position this function should be used in the same f |

## NavigationRegion2D
Inherits: `Node2D`

A traversable 2D region that [NavigationAgent2D]s can use for pathfinding.

| Signature | Notes |
|---|---|
| `void bake_navigation_polygon(on_thread: bool = true)` | Bakes the [NavigationPolygon]. If [param on_thread] is set to [code]true[/code] (default), the baking is done on a separate thread. |
| `void get_bounds()` | Returns the axis-aligned rectangle for the region's transformed navigation mesh. |
| `void get_navigation_layer_value(layer_number: int)` | Returns whether or not the specified layer of the [member navigation_layers] bitmask is enabled, given a [param layer_number] between 1 and 32. |
| `void get_navigation_map()` | Returns the current navigation map [RID] used by this region. |
| `void get_region_rid()` | Returns the [RID] of this region on the [NavigationServer2D]. |
| `void get_rid()` | Returns the [RID] of this region on the [NavigationServer2D]. Combined with [method NavigationServer2D.map_get_closest_point_owner] can be used to identify the [NavigationRegion2D] |
| `void is_baking()` | Returns [code]true[/code] when the [NavigationPolygon] is being baked on a background thread. |
| `void set_navigation_layer_value(layer_number: int, value: bool)` | Based on [param value], enables or disables the specified layer in the [member navigation_layers] bitmask, given a [param layer_number] between 1 and 32. |
| `void set_navigation_map(navigation_map: RID)` | Sets the [RID] of the navigation map this region should use. By default the region will automatically join the [World2D] default navigation map so this function is only required to |

## Tween
Inherits: `RefCounted`

Lightweight object used for general-purpose animation via script, using [Tweener]s.

| Signature | Notes |
|---|---|
| `void bind_node(node: Node)` | Binds this [Tween] with the given [param node]. [Tween]s are processed directly by the [SceneTree], so they run independently of the animated nodes. When you bind a [Node] with the |
| `void chain()` | Used to chain two [Tweener]s after [method set_parallel] is called with [code]true[/code]. [codeblocks] [gdscript] var tween = create_tween().set_parallel(true) tween.tween_propert |
| `void custom_step(delta: float)` | Processes the [Tween] by the given [param delta] value, in seconds. This is mostly useful for manual control when the [Tween] is paused. It can also be used to end the [Tween] anim |
| `void get_loops_left()` | Returns the number of remaining loops for this [Tween] (see [method set_loops]). A return value of [code]-1[/code] indicates an infinitely looping [Tween], and a return value of [c |
| `void get_total_elapsed_time()` | Returns the total time in seconds the [Tween] has been animating (i.e. the time since it started, not counting pauses etc.). The time is affected by [method set_speed_scale], and [ |
| `void has_tweeners()` | Returns [code]true[/code] if any [Tweener] has been added to the [Tween] and the [Tween] is valid. Useful when tweeners are added dynamically and the tween can end up empty. Killin |
| `void interpolate_value(initial_value: Variant, delta_value: Variant, elapsed_time: float, duration: float, trans_type: int, ease_type: int)` | This method can be used for manual interpolation of a value, when you don't want [Tween] to do animating for you. It's similar to [method @GlobalScope.lerp], but with support for c |
| `void is_running()` | Returns whether the [Tween] is currently running, i.e. it wasn't paused and it's not finished. |
| `void is_valid()` | Returns whether the [Tween] is valid. A valid [Tween] is a [Tween] contained by the scene tree (i.e. the array from [method SceneTree.get_processed_tweens] will contain this [Tween |
| `void kill()` | Aborts all tweening operations and invalidates the [Tween]. |
| `void parallel()` | Makes the next [Tweener] run parallelly to the previous one. [codeblocks] [gdscript] var tween = create_tween() tween.tween_property(...) tween.parallel().tween_property(...) tween |
| `void pause()` | Pauses the tweening. The animation can be resumed by using [method play]. [b]Note:[/b] If a Tween is paused and not bound to any node, it will exist indefinitely until manually sta |
| `void play()` | Resumes a paused or stopped [Tween]. |
| `void set_ease(ease: int)` | Sets the default ease type for [PropertyTweener]s and [MethodTweener]s appended after this method. Before this method is called, the default ease type is [constant EASE_IN_OUT]. [c |
| `void set_ignore_time_scale(ignore: bool = true)` | If [param ignore] is [code]true[/code], the tween will ignore [member Engine.time_scale] and update with the real, elapsed time. This affects all [Tweener]s and their delays. Defau |
| `void set_loops(loops: int = 0)` | Sets the number of times the tweening sequence will be repeated, i.e. [code]set_loops(2)[/code] will run the animation twice. Calling this method without arguments will make the [T |
| `void set_parallel(parallel: bool = true)` | If [param parallel] is [code]true[/code], the [Tweener]s appended after this method will by default run simultaneously, as opposed to sequentially. [b]Note:[/b] Just like with [met |
| `void set_pause_mode(mode: int)` | Determines the behavior of the [Tween] when the [SceneTree] is paused. Default value is [constant TWEEN_PAUSE_BOUND]. |
| `void set_process_mode(mode: int)` | Determines whether the [Tween] should run after process frames (see [method Node._process]) or physics frames (see [method Node._physics_process]). Default value is [constant TWEEN |
| `void set_speed_scale(speed: float)` | Scales the speed of tweening. This affects all [Tweener]s and their delays. |
| `void set_trans(trans: int)` | Sets the default transition type for [PropertyTweener]s and [MethodTweener]s appended after this method. Before this method is called, the default transition type is [constant TRAN |
| `void stop()` | Stops the tweening and resets the [Tween] to its initial state. This will not remove any appended [Tweener]s. [b]Note:[/b] This does [i]not[/i] reset targets of [PropertyTweener]s  |
| `void tween_await(signal: Signal)` | Creates and appends an [AwaitTweener]. This method can be used to await a signal to be emitted and create asynchronous animations or cutscenes. The animation will not progress to t |
| `void tween_callback(callback: Callable)` | Creates and appends a [CallbackTweener]. This method can be used to call an arbitrary method in any object. Use [method Callable.bind] to bind additional arguments for the call. [b |
| `void tween_interval(time: float)` | Creates and appends an [IntervalTweener]. This method can be used to create delays in the tween animation, as an alternative to using the delay in other [Tweener]s, or when there's |
| `void tween_method(method: Callable, from: Variant, to: Variant, duration: float)` | Creates and appends a [MethodTweener]. This method is similar to a combination of [method tween_callback] and [method tween_property]. It calls a method over time with a tweened va |
| `void tween_property(object: Object, property: NodePath, final_val: Variant, duration: float)` | Creates and appends a [PropertyTweener]. This method tweens a [param property] of an [param object] between an initial value and [param final_val] in a span of time equal to [param |
| `void tween_subtween(subtween: Tween)` | Creates and appends a [SubtweenTweener]. This method can be used to nest [param subtween] within this [Tween], allowing for the creation of more complex and composable sequences. [ |

## Timer
Inherits: `Node`

A countdown timer.

| Signature | Notes |
|---|---|
| `void is_stopped()` | Returns [code]true[/code] if the timer is stopped or has not started. |
| `void start(time_sec: float = -1)` | Starts the timer, or resets the timer if it was started already. Fails if the timer is not inside the scene tree. If [param time_sec] is greater than [code]0[/code], this value is  |
| `void stop()` | Stops the timer. See also [member paused]. Unlike [method start], this can safely be called if the timer is not inside the scene tree. [b]Note:[/b] Calling [method stop] does not e |

## Engine
Inherits: `Object`

Provides access to engine properties.

| Signature | Notes |
|---|---|
| `void capture_script_backtraces(include_variables: bool = false)` | Captures and returns backtraces from all registered script languages. By default, the returned [ScriptBacktrace] will only contain stack frames in editor builds and debug builds. T |
| `void get_architecture_name()` | Returns the name of the CPU architecture the Godot binary was built for. Possible return values include [code]"x86_64"[/code], [code]"x86_32"[/code], [code]"arm64"[/code], [code]"a |
| `void get_author_info()` | Returns the engine author information as a [Dictionary], where each entry is an [Array] of strings with the names of notable contributors to the Godot Engine: [code]lead_developers |
| `void get_copyright_info()` | Returns an [Array] of dictionaries with copyright information for every component of Godot's source code. Every [Dictionary] contains a [code]name[/code] identifier, and a [code]pa |
| `void get_donor_info()` | Returns a [Dictionary] of categorized donor names. Each entry is an [Array] of strings: {[code]platinum_sponsors[/code], [code]gold_sponsors[/code], [code]silver_sponsors[/code], [ |
| `void get_frames_drawn()` | Returns the total number of frames drawn since the engine started. [b]Note:[/b] On headless platforms, or if rendering is disabled with [code]--disable-render-loop[/code] via comma |
| `void get_frames_per_second()` | Returns the average frames rendered every second (FPS), also known as the framerate. |
| `void get_license_info()` | Returns a [Dictionary] of licenses used by Godot and included third party components. Each entry is a license name (such as "[url=https://en.wikipedia.org/wiki/MIT_License#Ambiguit |
| `void get_license_text()` | Returns the full Godot license text. |
| `void get_main_loop()` | Returns the instance of the [MainLoop]. This is usually the main [SceneTree] and is the same as [method Node.get_tree]. [b]Note:[/b] The type instantiated as the main loop can chan |
| `void get_physics_frames()` | Returns the total number of frames passed since the engine started. This number is increased every [b]physics frame[/b]. See also [method get_process_frames]. This method can be us |
| `void get_physics_interpolation_fraction()` | Returns the fraction through the current physics tick we are at the time of rendering the frame. This can be used to implement fixed timestep interpolation. |
| `void get_process_frames()` | Returns the total number of frames passed since the engine started. This number is increased every [b]process frame[/b], regardless of whether the render loop is enabled. See also  |
| `void get_script_language(index: int)` | Returns an instance of a [ScriptLanguage] with the given [param index]. |
| `void get_script_language_count()` | Returns the number of available script languages. Use with [method get_script_language]. |
| `void get_singleton(name: StringName)` | Returns the global singleton with the given [param name], or [code]null[/code] if it does not exist. Often used for plugins. See also [method has_singleton] and [method get_singlet |
| `void get_singleton_list()` | Returns a list of names of all available global singletons. See also [method get_singleton]. |
| `void get_version_info()` | Returns the current engine version information as a [Dictionary] containing the following entries: - [code]major[/code] - Major version number as an int; - [code]minor[/code] - Min |
| `void get_write_movie_path()` | Returns the path to the [MovieWriter]'s output file, or an empty string if the engine wasn't started in Movie Maker mode. The default path can be changed in [member ProjectSettings |
| `void has_singleton(name: StringName)` | Returns [code]true[/code] if a singleton with the given [param name] exists in the global scope. See also [method get_singleton]. [codeblocks] [gdscript] print(Engine.has_singleton |
| `void is_editor_hint()` | Returns [code]true[/code] if the script is currently running inside the editor, otherwise returns [code]false[/code]. This is useful for [code]@tool[/code] scripts to conditionally |
| `void is_embedded_in_editor()` | Returns [code]true[/code] if the engine is running embedded in the editor. This is useful to prevent attempting to update window mode or window flags that are not supported when ru |
| `void is_in_physics_frame()` | Returns [code]true[/code] if the engine is inside the fixed physics process step of the main loop. [codeblock] func _enter_tree(): # Depending on when the node is added to the tree |
| `void register_script_language(language: ScriptLanguage)` | Registers a [ScriptLanguage] instance to be available with [code]ScriptServer[/code]. Returns: - [constant OK] on success; - [constant ERR_UNAVAILABLE] if [code]ScriptServer[/code] |
| `void register_singleton(name: StringName, instance: Object)` | Registers the given [Object] [param instance] as a singleton, available globally under [param name]. Useful for plugins. |
| `void unregister_script_language(language: ScriptLanguage)` | Unregisters the [ScriptLanguage] instance from [code]ScriptServer[/code]. Returns: - [constant OK] on success; - [constant ERR_DOES_NOT_EXIST] if the language is not registered in  |
| `void unregister_singleton(name: StringName)` | Removes the singleton registered under [param name]. The singleton object is [i]not[/i] freed. Only works with user-defined singletons registered with [method register_singleton]. |

## OS
Inherits: `Object`

Provides access to common operating system functionalities.

| Signature | Notes |
|---|---|
| `void add_logger(logger: Logger)` | Add a custom logger to intercept the internal message stream. |
| `void alert(text: String, title: String = "Alert!")` | Displays a modal dialog box using the host platform's implementation. The engine execution is blocked until the dialog is closed. |
| `void close_midi_inputs()` | Shuts down the system MIDI driver. Godot will no longer receive [InputEventMIDI]. See also [method open_midi_inputs] and [method get_connected_midi_inputs]. [b]Note:[/b] This metho |
| `void crash(message: String)` | Crashes the engine (or the editor if called within a [code]@tool[/code] script). See also [method kill]. [b]Note:[/b] This method should [i]only[/i] be used for testing the system' |
| `void create_instance(arguments: PackedStringArray)` | Creates a new instance of Godot that runs independently. The [param arguments] are used in the given order and separated by a space. If the process is successfully created, this me |
| `void create_process(path: String, arguments: PackedStringArray, open_console: bool = false)` | Creates a new process that runs independently of Godot. It will not terminate when Godot terminates. The path specified in [param path] must exist and be an executable file or macO |
| `void delay_msec(msec: int)` | Delays execution of the current thread by [param msec] milliseconds. [param msec] must be greater than or equal to [code]0[/code]. Otherwise, [method delay_msec] does nothing and p |
| `void delay_usec(usec: int)` | Delays execution of the current thread by [param usec] microseconds. [param usec] must be greater than or equal to [code]0[/code]. Otherwise, [method delay_usec] does nothing and p |
| `void execute(path: String, arguments: PackedStringArray, output: Array = [], read_stderr: bool = false, open_console: bool = false)` | Executes the given process in a [i]blocking[/i] way. The file specified in [param path] must exist and be executable. The system path resolution will be used. The [param arguments] |
| `void execute_with_pipe(path: String, arguments: PackedStringArray, blocking: bool = true)` | Creates a new process that runs independently of Godot with redirected IO. It will not terminate when Godot terminates. The path specified in [param path] must exist and be an exec |
| `void find_keycode_from_string(string: String)` | Finds the keycode for the given string. The returned values are equivalent to the [enum Key] constants. [codeblocks] [gdscript] print(OS.find_keycode_from_string("C")) # Prints 67  |
| `void get_cache_dir()` | Returns the [i]global[/i] cache data directory according to the operating system's standards. On the Linux/BSD platform, this path can be overridden by setting the [code]XDG_CACHE_ |
| `void get_cmdline_args()` | Returns the command-line arguments passed to the engine, excluding arguments processed by the engine, such as [code]--headless[/code] and [code]--fullscreen[/code]. [codeblock] # G |
| `void get_cmdline_user_args()` | Returns the command-line user arguments passed to the engine. User arguments are ignored by the engine and reserved for the user. They are passed after the double dash [code]--[/co |
| `void get_config_dir()` | Returns the [i]global[/i] user configuration directory according to the operating system's standards. On the Linux/BSD platform, this path can be overridden by setting the [code]XD |
| `void get_connected_midi_inputs()` | Returns an array of connected MIDI device names, if they exist. Returns an empty array if the system MIDI driver has not previously been initialized with [method open_midi_inputs]. |
| `void get_data_dir()` | Returns the [i]global[/i] user data directory according to the operating system's standards. On the Linux/BSD platform, this path can be overridden by setting the [code]XDG_DATA_HO |
| `void get_distribution_name()` | Returns the name of the distribution for Linux and BSD platforms (e.g. "Ubuntu", "Manjaro", "OpenBSD", etc.). Returns the same value as [method get_name] for stock Android ROMs, bu |
| `void get_entropy(size: int)` | Generates a [PackedByteArray] of cryptographically secure random bytes with given [param size]. [b]Note:[/b] Generating large quantities of bytes using this method can result in lo |
| `void get_environment(variable: String)` | Returns the value of the given environment variable, or an empty string if [param variable] doesn't exist. [b]Note:[/b] Double-check the casing of [param variable]. Environment var |
| `void get_executable_path()` | Returns the file path to the current engine executable. [b]Note:[/b] On macOS, if you want to launch another instance of Godot, always use [method create_instance] instead of relyi |
| `void get_granted_permissions()` | On Android devices: Returns the list of dangerous permissions that have been granted. On macOS: Returns the list of granted permissions and user selected folders accessible to the  |
| `void get_keycode_string(code: int)` | Returns the given keycode as a [String]. [codeblocks] [gdscript] print(OS.get_keycode_string(KEY_C)) # Prints "C" print(OS.get_keycode_string(KEY_ESCAPE)) # Prints "Escape" print(O |
| `void get_locale()` | Returns the host OS locale as a [String] of the form [code]language_Script_COUNTRY_VARIANT@extra[/code]. Every substring after [code]language[/code] is optional and may not exist.  |
| `void get_locale_language()` | Returns the host OS locale's 2 or 3-letter [url=https://en.wikipedia.org/wiki/List_of_ISO_639-1_codes]language code[/url] as a string which should be consistent on all platforms. T |
| `void get_main_thread_id()` | Returns the ID of the main thread. See [method get_thread_caller_id]. [b]Note:[/b] Thread IDs are not deterministic and may be reused across application restarts. |
| `void get_memory_info()` | Returns a [Dictionary] containing information about the current memory with the following entries: - [code]"physical"[/code] - total amount of usable physical memory in bytes. This |
| `void get_model_name()` | Returns the model name of the current device. [b]Note:[/b] This method is implemented on Android, iOS, macOS, and Windows. Returns [code]"GenericDevice"[/code] on unsupported platf |
| `void get_name()` | Returns the name of the host platform. - On Windows, this is [code]"Windows"[/code]. - On macOS, this is [code]"macOS"[/code]. - On Linux-based operating systems, this is [code]"Li |
| `void get_preferred_locales()` | Returns an array of locales preferred by the user, in order of preference. Each locale is as a [String] on the form [code]language_Script_COUNTRY_VARIANT@extra[/code]. Every substr |
| `void get_process_exit_code(pid: int)` | Returns the exit code of a spawned process once it has finished running (see [method is_process_running]). Returns [code]-1[/code] if the [param pid] is not a PID of a spawned chil |
| `void get_process_id()` | Returns the number used by the host machine to uniquely identify this application. [b]Note:[/b] On Web, this method always returns [code]0[/code]. |
| `void get_processor_count()` | Returns the number of [i]logical[/i] CPU cores available on the host machine. On CPUs with HyperThreading enabled, this number will be greater than the number of [i]physical[/i] CP |
| `void get_processor_name()` | Returns the full name of the CPU model on the host machine (e.g. [code]"Intel(R) Core(TM) i7-6700K CPU @ 4.00GHz"[/code]). [b]Note:[/b] This method is only implemented on Windows,  |
| `void get_restart_on_exit_arguments()` | Returns the list of command line arguments that will be used when the project automatically restarts using [method set_restart_on_exit]. See also [method is_restart_on_exit_set]. |
| `void get_static_memory_peak_usage()` | Returns the maximum amount of static memory used. Only works in debug builds. |
| `void get_static_memory_usage()` | Returns the amount of static memory being used by the program in bytes. Only works in debug builds. |
| `void get_stderr_type()` | Returns the type of the standard error device. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. |
| `void get_stdin_type()` | Returns the type of the standard input device. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. [b]Note:[/b] On exported Windows builds, run the console wrappe |
| `void get_stdout_type()` | Returns the type of the standard output device. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. |
| `void get_system_ca_certificates()` | Returns the list of certification authorities trusted by the operating system as a string of concatenated certificates in PEM format. |
| `void get_system_dir(dir: int, shared_storage: bool = true)` | Returns the path to commonly used folders across different platforms, as defined by [param dir]. See the [enum SystemDir] constants for available locations. [b]Note:[/b] This metho |
| `void get_system_font_path(font_name: String, weight: int = 400, stretch: int = 100, italic: bool = false)` | Returns the path to the system font file with [param font_name] and style. Returns an empty string if no matching fonts found. The following aliases can be used to request default  |
| `void get_system_font_path_for_text(font_name: String, text: String, locale: String = "", script: String = "", weight: int = 400, stretch: int = 100, italic: bool = false)` | Returns an array of the system substitute font file paths, which are similar to the font with [param font_name] and style for the specified text, locale, and script. Returns an emp |
| `void get_system_fonts()` | Returns the list of font family names available. [b]Note:[/b] This method is implemented on Android, iOS, Linux, macOS and Windows. |
| `void get_temp_dir()` | Returns the [i]global[/i] temporary data directory according to the operating system's standards. |
| `void get_thread_caller_id()` | Returns the ID of the current thread. This can be used in logs to ease debugging of multi-threaded applications. [b]Note:[/b] Thread IDs are not deterministic and may be reused acr |
| `void get_unique_id()` | Returns a string that is unique to the device. [b]Note:[/b] This string may change without notice if the user reinstalls their operating system, upgrades it, or modifies their hard |
| `void get_user_data_dir()` | Returns the absolute directory path where user data is written (the [code]user://[/code] directory in Godot). The path depends on the project name and [member ProjectSettings.appli |
| `void get_version()` | Returns the exact production and build version of the operating system. This is different from the branded version used in marketing. This helps to distinguish between different re |
| `void get_version_alias()` | Returns the branded version used in marketing, followed by the build number (on Windows), the version number (on macOS), or the SDK version and incremental build number (on Android |
| `void get_video_adapter_driver_info()` | Returns the video adapter driver name and version for the user's currently active graphics card, as a [PackedStringArray]. See also [method RenderingServer.get_video_adapter_api_ve |
| `void has_environment(variable: String)` | Returns [code]true[/code] if the environment variable with the name [param variable] exists. [b]Note:[/b] Double-check the casing of [param variable]. Environment variable names ar |
| `void has_feature(tag_name: String)` | Returns [code]true[/code] if the feature for the given feature tag is supported in the currently running instance, depending on the platform, build, etc. Can be used to check wheth |
| `void is_debug_build()` | Returns [code]true[/code] if the Godot binary used to run the project is a [i]debug[/i] export template, or when running in the editor. Returns [code]false[/code] if the Godot bina |
| `void is_keycode_unicode(code: int)` | Returns [code]true[/code] if the input keycode corresponds to a Unicode character. For a list of codes, see the [enum Key] constants. [codeblocks] [gdscript] print(OS.is_keycode_un |
| `void is_process_running(pid: int)` | Returns [code]true[/code] if the child process ID ([param pid]) is still running or [code]false[/code] if it has terminated. [param pid] must be a valid ID generated from [method c |
| `void is_restart_on_exit_set()` | Returns [code]true[/code] if the project will automatically restart when it exits for any reason, [code]false[/code] otherwise. See also [method set_restart_on_exit] and [method ge |
| `void is_sandboxed()` | Returns [code]true[/code] if the application is running in the sandbox. [b]Note:[/b] This method is only implemented on macOS and Linux. |
| `void is_stdout_verbose()` | Returns [code]true[/code] if the engine was executed with the [code]--verbose[/code] or [code]-v[/code] command line argument, or if [member ProjectSettings.debug/settings/stdout/v |
| `void is_userfs_persistent()` | Returns [code]true[/code] if the [code]user://[/code] file system is persistent, that is, its state is the same after a player quits and starts the game again. Relevant to the Web  |
| `void kill(pid: int)` | Kill (terminate) the process identified by the given process ID ([param pid]), such as the ID returned by [method execute] in non-blocking mode. See also [method crash]. [b]Note:[/ |
| `void move_to_trash(path: String)` | Moves the file or directory at the given [param path] to the system's recycle bin. See also [method DirAccess.remove]. The method takes only global paths, so you may need to use [m |
| `void open_midi_inputs()` | Initializes the singleton for the system MIDI driver, allowing Godot to receive [InputEventMIDI]. See also [method get_connected_midi_inputs] and [method close_midi_inputs]. [b]Not |
| `void open_with_program(program_path: String, paths: PackedStringArray)` | Opens one or more files/directories with the specified application. The [param program_path] specifies the path to the application to use for opening the files, and [param paths] c |
| `void read_buffer_from_stdin(buffer_size: int = 1024)` | Reads a user input as raw data from the standard input. This operation can be [i]blocking[/i], which causes the window to freeze if [method read_buffer_from_stdin] is called on the |
| `void read_string_from_stdin(buffer_size: int = 1024)` | Reads a user input as a UTF-8 encoded string from the standard input. This operation can be [i]blocking[/i], which causes the window to freeze if [method read_string_from_stdin] is |
| `void remove_logger(logger: Logger)` | Remove a custom logger added by [method add_logger]. |
| `void request_permission(name: String)` | Requests permission from the OS for the given [param name]. Returns [code]true[/code] if the permission has already been granted. See also [signal MainLoop.on_request_permissions_r |
| `void request_permissions()` | Requests [i]dangerous[/i] permissions from the OS. Returns [code]true[/code] if permissions have already been granted. See also [signal MainLoop.on_request_permissions_result]. [b] |
| `void revoke_granted_permissions()` | On macOS (sandboxed applications only), this function clears list of user selected folders accessible to the application. |
| `void set_environment(variable: String, value: String)` | Sets the value of the environment variable [param variable] to [param value]. The environment variable will be set for the Godot process and any process executed with [method execu |
| `void set_restart_on_exit(restart: bool, arguments: PackedStringArray = PackedStringArray())` | If [param restart] is [code]true[/code], restarts the project automatically when it is exited with [method SceneTree.quit] or [constant Node.NOTIFICATION_WM_CLOSE_REQUEST]. Command |
| `void set_thread_name(name: String)` | Assigns the given name to the current thread. Returns [constant ERR_UNAVAILABLE] if unavailable on the current platform. |
| `void set_use_file_access_save_and_swap(enabled: bool)` | If [param enabled] is [code]true[/code], when opening a file for writing, a temporary file is used in its place. When closed, it is automatically applied to the target file. This c |
| `void shell_open(uri: String)` | Requests the OS to open a resource identified by [param uri] with the most appropriate program. For example: - [code]OS.shell_open("C:\\Users\\name\\Downloads")[/code] on Windows o |
| `void shell_show_in_file_manager(file_or_dir_path: String, open_folder: bool = true)` | Requests the OS to open the file manager, navigate to the given [param file_or_dir_path] and select the target file or folder. If [param open_folder] is [code]true[/code] and [para |
| `void unset_environment(variable: String)` | Removes the given environment variable from the current environment, if it exists. The [param variable] name cannot be empty or include the [code]=[/code] character. The environmen |

## Time
Inherits: `Object`

A singleton for working with time data.

| Signature | Notes |
|---|---|
| `void get_date_dict_from_system(utc: bool = false)` | Returns the current date as a dictionary of keys: [code]year[/code], [code]month[/code], [code]day[/code], and [code]weekday[/code]. The returned values are in the system's local t |
| `void get_date_dict_from_unix_time(unix_time_val: int)` | Converts the given Unix timestamp to a dictionary of keys: [code]year[/code], [code]month[/code], [code]day[/code], and [code]weekday[/code]. |
| `void get_date_string_from_system(utc: bool = false)` | Returns the current date as an ISO 8601 date string (YYYY-MM-DD). The returned values are in the system's local time when [param utc] is [code]false[/code], otherwise they are in U |
| `void get_date_string_from_unix_time(unix_time_val: int)` | Converts the given Unix timestamp to an ISO 8601 date string (YYYY-MM-DD). |
| `void get_datetime_dict_from_datetime_string(datetime: String, weekday: bool)` | Converts the given ISO 8601 date and time string (YYYY-MM-DDTHH:MM:SS) to a dictionary of keys: [code]year[/code], [code]month[/code], [code]day[/code], [code skip-lint]weekday[/co |
| `void get_datetime_dict_from_system(utc: bool = false)` | Returns the current date as a dictionary of keys: [code]year[/code], [code]month[/code], [code]day[/code], [code]weekday[/code], [code]hour[/code], [code]minute[/code], [code]secon |
| `void get_datetime_dict_from_unix_time(unix_time_val: int)` | Converts the given Unix timestamp to a dictionary of keys: [code]year[/code], [code]month[/code], [code]day[/code], [code]weekday[/code], [code]hour[/code], [code]minute[/code], an |
| `void get_datetime_string_from_datetime_dict(datetime: Dictionary, use_space: bool)` | Converts the given dictionary of keys to an ISO 8601 date and time string (YYYY-MM-DDTHH:MM:SS). The given dictionary can be populated with the following keys: [code]year[/code], [ |
| `void get_datetime_string_from_system(utc: bool = false, use_space: bool = false)` | Returns the current date and time as an ISO 8601 date and time string (YYYY-MM-DDTHH:MM:SS). The returned values are in the system's local time when [param utc] is [code]false[/cod |
| `void get_datetime_string_from_unix_time(unix_time_val: int, use_space: bool = false)` | Converts the given Unix timestamp to an ISO 8601 date and time string (YYYY-MM-DDTHH:MM:SS). If [param use_space] is [code]true[/code], the date and time bits are separated by an e |
| `void get_offset_string_from_offset_minutes(offset_minutes: int)` | Converts the given timezone offset in minutes to a timezone offset string. For example, -480 returns "-08:00", 345 returns "+05:45", and 0 returns "+00:00". |
| `void get_ticks_msec()` | Returns the amount of time passed in milliseconds since the engine started. Will always be positive or 0 and uses a 64-bit value (it will wrap after roughly 500 million years). |
| `void get_ticks_usec()` | Returns the amount of time passed in microseconds since the engine started. Will always be positive or 0 and uses a 64-bit value (it will wrap after roughly half a million years). |
| `void get_time_dict_from_system(utc: bool = false)` | Returns the current time as a dictionary of keys: [code]hour[/code], [code]minute[/code], and [code]second[/code]. The returned values are in the system's local time when [param ut |
| `void get_time_dict_from_unix_time(unix_time_val: int)` | Converts the given time to a dictionary of keys: [code]hour[/code], [code]minute[/code], and [code]second[/code]. |
| `void get_time_string_from_system(utc: bool = false)` | Returns the current time as an ISO 8601 time string (HH:MM:SS). The returned values are in the system's local time when [param utc] is [code]false[/code], otherwise they are in UTC |
| `void get_time_string_from_unix_time(unix_time_val: int)` | Converts the given Unix timestamp to an ISO 8601 time string (HH:MM:SS). |
| `void get_time_zone_from_system()` | Returns the current time zone as a dictionary of keys: [code]bias[/code] and [code]name[/code]. - [code]bias[/code] is the offset from UTC in minutes, since not all time zones are  |
| `void get_unix_time_from_datetime_dict(datetime: Dictionary)` | Converts a dictionary of time values to a Unix timestamp. The given dictionary can be populated with the following keys: [code]year[/code], [code]month[/code], [code]day[/code], [c |
| `void get_unix_time_from_datetime_string(datetime: String)` | Converts the given ISO 8601 date and/or time string to a Unix timestamp. The string can contain a date only, a time only, or both. [b]Note:[/b] Unix timestamps are often in UTC. Th |
| `void get_unix_time_from_system()` | Returns the current Unix timestamp in seconds based on the system time in UTC. This method is implemented by the operating system and always returns the time in UTC. The Unix times |

## FileAccess
Inherits: `RefCounted`

Provides methods for file reading and writing operations.

| Signature | Notes |
|---|---|
| `void close()` | Closes the currently opened file and prevents subsequent read/write operations. Use [method flush] to persist the data to disk without closing the file. [b]Note:[/b] [FileAccess] w |
| `void create_temp(mode_flags: int, prefix: String = "", extension: String = "", keep: bool = false)` | Creates a temporary file. This file will be freed when the returned [FileAccess] is freed. If [param prefix] is not empty, it will be prefixed to the file name, separated by a [cod |
| `void eof_reached()` | Returns [code]true[/code] if the file cursor has already read past the end of the file. [b]Note:[/b] [code]eof_reached() == false[/code] cannot be used to check whether there is mo |
| `void file_exists(path: String)` | Returns [code]true[/code] if the file exists in the given path. [b]Note:[/b] Many resources types are imported (e.g. textures or sound files), and their source asset will not be in |
| `void flush()` | Writes the file's buffer to disk. Flushing is automatically performed when the file is closed. This means you don't need to call [method flush] manually before closing a file. Stil |
| `void get_8()` | Returns the next 8 bits from the file as an integer. This advances the file cursor by 1 byte. See [method store_8] for details on what values can be stored and retrieved this way. |
| `void get_16()` | Returns the next 16 bits from the file as an integer. This advances the file cursor by 2 bytes. See [method store_16] for details on what values can be stored and retrieved this wa |
| `void get_32()` | Returns the next 32 bits from the file as an integer. This advances the file cursor by 4 bytes. See [method store_32] for details on what values can be stored and retrieved this wa |
| `void get_64()` | Returns the next 64 bits from the file as an integer. This advances the file cursor by 8 bytes. See [method store_64] for details on what values can be stored and retrieved this wa |
| `void get_access_time(file: String)` | Returns the last time the [param file] was accessed in Unix timestamp format, or [code]0[/code] on error. This Unix timestamp can be converted to another format using the [Time] si |
| `void get_as_text()` | Returns the whole file as a [String]. Text is interpreted as being UTF-8 encoded. This ignores the file cursor and does not affect it. |
| `void get_buffer(length: int)` | Returns next [param length] bytes of the file as a [PackedByteArray]. This advances the file cursor by [param length] bytes. |
| `void get_csv_line(delim: String = ",")` | Returns the next value of the file in CSV (Comma-Separated Values) format. You can pass a different delimiter [param delim] to use other than the default [code]","[/code] (comma).  |
| `void get_double()` | Returns the next 64 bits from the file as a floating-point number. This advances the file cursor by 8 bytes. |
| `void get_error()` | Returns the last error that happened when trying to perform operations. Compare with the [code]ERR_FILE_*[/code] constants from [enum Error]. |
| `void get_extended_attribute(file: String, attribute_name: String)` | Reads the file extended attribute with name [param attribute_name] as a byte array. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. [b]Note:[/b] Extended attr |
| `void get_extended_attribute_string(file: String, attribute_name: String)` | Reads the file extended attribute with name [param attribute_name] as a UTF-8 encoded string. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. [b]Note:[/b] Ext |
| `void get_extended_attributes_list(file: String)` | Returns a list of file extended attributes. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. [b]Note:[/b] Extended attributes support depends on the file syste |
| `void get_file_as_bytes(path: String)` | Returns the whole [param path] file contents as a [PackedByteArray] without any decoding. Returns an empty [PackedByteArray] if an error occurred while opening the file. You can us |
| `void get_file_as_string(path: String)` | Returns the whole [param path] file contents as a [String]. Text is interpreted as being UTF-8 encoded. Returns an empty [String] if an error occurred while opening the file. You c |
| `void get_float()` | Returns the next 32 bits from the file as a floating-point number. This advances the file cursor by 4 bytes. |
| `void get_half()` | Returns the next 16 bits from the file as a half-precision floating-point number. This advances the file cursor by 2 bytes. |
| `void get_hidden_attribute(file: String)` | Returns [code]true[/code] if the [b]hidden[/b] attribute is set on the file at the given path. [b]Note:[/b] This method is implemented on iOS, BSD, macOS, and Windows. |
| `void get_length()` | Returns the size of the file in bytes. For a pipe, returns the number of bytes available for reading from the pipe. |
| `void get_line()` | Returns the next line of the file as a [String]. The returned string doesn't include newline ([code]\n[/code]) or carriage return ([code]\r[/code]) characters, but does include any |
| `void get_md5(path: String)` | Returns an MD5 String representing the file at the given path or an empty [String] on failure. |
| `void get_modified_time(file: String)` | Returns the last time the [param file] was modified in Unix timestamp format, or [code]0[/code] on error. This Unix timestamp can be converted to another format using the [Time] si |
| `void get_open_error()` | Returns the result of the last [method open] call in the current thread. |
| `void get_pascal_string()` | Returns a [String] saved in Pascal format from the file, meaning that the length of the string is explicitly stored at the start. See [method store_pascal_string]. This may include |
| `void get_path()` | Returns the path as a [String] for the current open file. |
| `void get_path_absolute()` | Returns the absolute path as a [String] for the current open file. |
| `void get_position()` | Returns the file cursor's position in bytes from the beginning of the file. This is the file reading/writing cursor set by [method seek] or [method seek_end] and advanced by read/w |
| `void get_read_only_attribute(file: String)` | Returns [code]true[/code] if the [b]read only[/b] attribute is set on the file at the given path. [b]Note:[/b] This method is implemented on iOS, BSD, macOS, and Windows. |
| `void get_real()` | Returns the next bits from the file as a floating-point number. This advances the file cursor by either 4 or 8 bytes, depending on the precision used by the Godot build that saved  |
| `void get_sha256(path: String)` | Returns an SHA-256 [String] representing the file at the given path or an empty [String] on failure. |
| `void get_size(file: String)` | Returns the size of the file at the given path, in bytes, or [code]-1[/code] on error. |
| `void get_unix_permissions(file: String)` | Returns the UNIX permissions of the file at the given path. [b]Note:[/b] This method is implemented on iOS, Linux/BSD, and macOS. |
| `void get_var(allow_objects: bool = false)` | Returns the next [Variant] value from the file. If [param allow_objects] is [code]true[/code], decoding objects is allowed. This advances the file cursor by the number of bytes rea |
| `void is_open()` | Returns [code]true[/code] if the file is currently opened. |
| `void open(path: String, flags: int)` | Creates a new [FileAccess] object and opens the file for writing or reading, depending on the flags. Returns [code]null[/code] if opening the file failed. You can use [method get_o |
| `void open_compressed(path: String, mode_flags: int, compression_mode: int = 0)` | Creates a new [FileAccess] object and opens a compressed file for reading or writing. [b]Note:[/b] [method open_compressed] can only read files that were saved by Godot, not third- |
| `void open_encrypted(path: String, mode_flags: int, key: PackedByteArray, iv: PackedByteArray = PackedByteArray())` | Creates a new [FileAccess] object and opens an encrypted file in write or read mode. You need to pass a binary key to encrypt/decrypt it. [b]Note:[/b] The provided key must be 32 b |
| `void open_encrypted_with_pass(path: String, mode_flags: int, pass: String)` | Creates a new [FileAccess] object and opens an encrypted file in write or read mode. You need to pass a password to encrypt/decrypt it. Returns [code]null[/code] if opening the fil |
| `void remove_extended_attribute(file: String, attribute_name: String)` | Removes file extended attribute with name [param attribute_name]. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. [b]Note:[/b] Extended attributes support dep |
| `void resize(length: int)` | Resizes the file to a specified length. The file must be open in a mode that permits writing. If the file is extended, NUL characters are appended. If the file is truncated, all da |
| `void seek(position: int)` | Sets the file cursor to the specified position in bytes, from the beginning of the file. This changes the value returned by [method get_position]. |
| `void seek_end(position: int = 0)` | Sets the file cursor to the specified position in bytes, from the end of the file. This changes the value returned by [method get_position]. [b]Note:[/b] This is an offset, so you  |
| `void set_extended_attribute(file: String, attribute_name: String, data: PackedByteArray)` | Writes file extended attribute with name [param attribute_name] as a byte array. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. [b]Note:[/b] Extended attribu |
| `void set_extended_attribute_string(file: String, attribute_name: String, data: String)` | Writes file extended attribute with name [param attribute_name] as a UTF-8 encoded string. [b]Note:[/b] This method is implemented on Linux, macOS, and Windows. [b]Note:[/b] Extend |
| `void set_hidden_attribute(file: String, hidden: bool)` | Sets file [b]hidden[/b] attribute. [b]Note:[/b] This method is implemented on iOS, BSD, macOS, and Windows. |
| `void set_read_only_attribute(file: String, ro: bool)` | Sets file [b]read only[/b] attribute. [b]Note:[/b] This method is implemented on iOS, BSD, macOS, and Windows. |
| `void set_unix_permissions(file: String, permissions: int)` | Sets file UNIX permissions. [b]Note:[/b] This method is implemented on iOS, Linux/BSD, and macOS. |
| `void store_8(value: int)` | Stores an integer as 8 bits in the file. This advances the file cursor by 1 byte. Returns [code]true[/code] if the operation is successful. [b]Note:[/b] The [param value] should li |
| `void store_16(value: int)` | Stores an integer as 16 bits in the file. This advances the file cursor by 2 bytes. Returns [code]true[/code] if the operation is successful. [b]Note:[/b] The [param value] should  |
| `void store_32(value: int)` | Stores an integer as 32 bits in the file. This advances the file cursor by 4 bytes. Returns [code]true[/code] if the operation is successful. [b]Note:[/b] The [param value] should  |
| `void store_64(value: int)` | Stores an integer as 64 bits in the file. This advances the file cursor by 8 bytes. Returns [code]true[/code] if the operation is successful. [b]Note:[/b] The [param value] must li |
| `void store_buffer(buffer: PackedByteArray)` | Stores the given array of bytes in the file. This advances the file cursor by the number of bytes written. Returns [code]true[/code] if the operation is successful. [b]Note:[/b] If |
| `void store_csv_line(values: PackedStringArray, delim: String = ",")` | Stores the given [PackedStringArray] in the file as a line formatted in the CSV (Comma-Separated Values) format. You can pass a different delimiter [param delim] to use other than  |
| `void store_double(value: float)` | Stores a floating-point number as 64 bits in the file. This advances the file cursor by 8 bytes. Returns [code]true[/code] if the operation is successful. [b]Note:[/b] If an error  |
| `void store_float(value: float)` | Stores a floating-point number as 32 bits in the file. This advances the file cursor by 4 bytes. Returns [code]true[/code] if the operation is successful. [b]Note:[/b] If an error  |
| `void store_half(value: float)` | Stores a half-precision floating-point number as 16 bits in the file. This advances the file cursor by 2 bytes. Returns [code]true[/code] if the operation is successful. [b]Note:[/ |
| `void store_line(line: String)` | Stores [param line] in the file followed by a newline character ([code]\n[/code]), encoding the text as UTF-8. This advances the file cursor by the length of the line, after the ne |
| `void store_pascal_string(string: String)` | Stores the given [String] as a line in the file in Pascal format (i.e. also store the length of the string). Text will be encoded as UTF-8. This advances the file cursor by the num |
| `void store_real(value: float)` | Stores a floating-point number in the file. This advances the file cursor by either 4 or 8 bytes, depending on the precision used by the current Godot build. If using a Godot build |
| `void store_string(string: String)` | Stores [param string] in the file without a newline character ([code]\n[/code]), encoding the text as UTF-8. This advances the file cursor by the length of the string in UTF-8 enco |
| `void store_var(value: Variant, full_objects: bool = false)` | Stores any Variant value in the file. If [param full_objects] is [code]true[/code], encoding objects is allowed (and can potentially include code). This advances the file cursor by |

## DirAccess
Inherits: `RefCounted`

Provides methods for managing directories and their content.

| Signature | Notes |
|---|---|
| `void change_dir(to_dir: String)` | Changes the currently opened directory to the one passed as an argument. The argument can be relative to the current directory (e.g. [code]newdir[/code] or [code]../newdir[/code]), |
| `void copy(from: String, to: String, chmod_flags: int = -1)` | Copies the [param from] file to the [param to] destination. Both arguments should be paths to files, either relative or absolute. If the destination file exists and is not access-p |
| `void copy_absolute(from: String, to: String, chmod_flags: int = -1)` | Static version of [method copy]. Supports only absolute paths. |
| `void create_link(source: String, target: String)` | Creates symbolic link between files or folders. [b]Note:[/b] On Windows, this method works only if the application is running with elevated privileges or Developer Mode is enabled. |
| `void create_temp(prefix: String = "", keep: bool = false)` | Creates a temporary directory. This directory will be freed when the returned [DirAccess] is freed. If [param prefix] is not empty, it will be prefixed to the directory name, separ |
| `void current_is_dir()` | Returns whether the current item processed with the last [method get_next] call is a directory ([code].[/code] and [code]..[/code] are considered directories). |
| `void dir_exists(path: String)` | Returns whether the target directory exists. The argument can be relative to the current directory, or an absolute path. [b]Note:[/b] The returned [bool] in the editor and after ex |
| `void dir_exists_absolute(path: String)` | Static version of [method dir_exists]. Supports only absolute paths. [b]Note:[/b] The returned [bool] in the editor and after exporting when used on a path in the [code]res://[/cod |
| `void file_exists(path: String)` | Returns whether the target file exists. The argument can be relative to the current directory, or an absolute path. For a static equivalent, use [method FileAccess.file_exists]. [b |
| `void get_current_dir(include_drive: bool = true)` | Returns the absolute path to the currently opened directory (e.g. [code]res://folder[/code] or [code]C:\tmp\folder[/code]). |
| `void get_current_drive()` | Returns the currently opened directory's drive index. See [method get_drive_name] to convert returned index to the name of the drive. |
| `void get_directories()` | Returns a [PackedStringArray] containing filenames of the directory contents, excluding files. The array is sorted alphabetically. Affected by [member include_hidden] and [member i |
| `void get_directories_at(path: String)` | Returns a [PackedStringArray] containing filenames of the directory contents, excluding files, at the given [param path]. The array is sorted alphabetically. Use [method get_direct |
| `void get_drive_count()` | On Windows, returns the number of drives (partitions) mounted on the current filesystem. On macOS and Android, returns the number of mounted volumes. On Linux, returns the number o |
| `void get_drive_label(idx: int)` | On Windows, returns the label of the drive (partition) passed as an argument. On other platforms, or if the requested drive does not exist, returns an empty String. |
| `void get_drive_name(idx: int)` | On Windows, returns the name of the drive (partition) passed as an argument (e.g. [code]C:[/code]). On macOS, returns the path to the mounted volume passed as an argument. On Linux |
| `void get_files()` | Returns a [PackedStringArray] containing filenames of the directory contents, excluding directories. The array is sorted alphabetically. Affected by [member include_hidden]. [b]Not |
| `void get_files_at(path: String)` | Returns a [PackedStringArray] containing filenames of the directory contents, excluding directories, at the given [param path]. The array is sorted alphabetically. Use [method get_ |
| `void get_filesystem_type()` | Returns file system type name of the current directory's disk. Returned values are uppercase strings like [code]NTFS[/code], [code]FAT32[/code], [code]EXFAT[/code], [code]APFS[/cod |
| `void get_next()` | Returns the next element (file or directory) in the current directory. The name of the file or directory is returned (and not its full path). Once the stream has been fully process |
| `void get_open_error()` | Returns the result of the last [method open] call in the current thread. |
| `void get_space_left()` | Returns the available space on the current directory's disk, in bytes. Returns [code]0[/code] if the platform-specific method to query the available space fails. |
| `void is_bundle(path: String)` | Returns [code]true[/code] if the directory is a macOS bundle. [b]Note:[/b] This method is implemented on macOS. |
| `void is_case_sensitive(path: String)` | Returns [code]true[/code] if the file system or directory use case sensitive file names. [b]Note:[/b] This method is implemented on macOS, Linux (for EXT4 and F2FS filesystems only |
| `void is_equivalent(path_a: String, path_b: String)` | Returns [code]true[/code] if paths [param path_a] and [param path_b] resolve to the same file system object. Returns [code]false[/code] otherwise, even if the files are bit-for-bit |
| `void is_link(path: String)` | Returns [code]true[/code] if the file or directory is a symbolic link, directory junction, or other reparse point. [b]Note:[/b] This method is implemented on macOS, Linux, and Wind |
| `void list_dir_begin()` | Initializes the stream used to list all files and directories using the [method get_next] function, closing the currently opened stream if needed. Once the stream has been processe |
| `void list_dir_end()` | Closes the current stream opened with [method list_dir_begin] (whether it has been fully processed with [method get_next] does not matter). |
| `void make_dir(path: String)` | Creates a directory. The argument can be relative to the current directory, or an absolute path. The target directory should be placed in an already existing directory (to create t |
| `void make_dir_absolute(path: String)` | Static version of [method make_dir]. Supports only absolute paths. |
| `void make_dir_recursive(path: String)` | Creates a target directory and all necessary intermediate directories in its path, by calling [method make_dir] recursively. The argument can be relative to the current directory,  |
| `void make_dir_recursive_absolute(path: String)` | Static version of [method make_dir_recursive]. Supports only absolute paths. |
| `void open(path: String)` | Creates a new [DirAccess] object and opens an existing directory of the filesystem. The [param path] argument can be within the project tree ([code]res://folder[/code]), the user d |
| `void read_link(path: String)` | Returns target of the symbolic link. [b]Note:[/b] This method is implemented on macOS, Linux, and Windows. |
| `void remove(path: String)` | Permanently deletes the target file or an empty directory. The argument can be relative to the current directory, or an absolute path. If the target directory is not empty, the ope |
| `void remove_absolute(path: String)` | Static version of [method remove]. Supports only absolute paths. |
| `void rename(from: String, to: String)` | Renames (move) the [param from] file or directory to the [param to] destination. Both arguments should be paths to files or directories, either relative or absolute. If the destina |
| `void rename_absolute(from: String, to: String)` | Static version of [method rename]. Supports only absolute paths. |

## JSON
Inherits: `Resource`

Helper class for creating and parsing JSON data.

| Signature | Notes |
|---|---|
| `void from_native(variant: Variant, full_objects: bool = false)` | Converts a native engine type to a JSON-compliant value. By default, objects are ignored for security reasons, unless [param full_objects] is [code]true[/code]. You can convert a n |
| `void get_error_line()` | Returns [code]0[/code] if the last call to [method parse] was successful, or the line number where the parse failed. |
| `void get_error_message()` | Returns an empty string if the last call to [method parse] was successful, or the error message if it failed. |
| `void get_parsed_text()` | Return the text parsed by [method parse] (requires passing [code]keep_text[/code] to [method parse]). |
| `void parse(json_text: String, keep_text: bool = false)` | Attempts to parse the [param json_text] provided. Returns an [enum Error]. If the parse was successful, it returns [constant OK] and the result can be retrieved using [member data] |
| `void parse_string(json_string: String)` | Attempts to parse the [param json_string] provided and returns the parsed data. Returns [code]null[/code] if parse failed. |
| `void stringify(data: Variant, indent: String = "", sort_keys: bool = true, full_precision: bool = false)` | Converts a [Variant] var to JSON text and returns the result. Useful for serializing data to store or send over the network. If [param sort_keys] is [code]true[/code], the keys of  |
| `void to_native(json: Variant, allow_objects: bool = false)` | Converts a JSON-compliant value that was created with [method from_native] back to native engine types. By default, objects are ignored for security reasons, unless [param allow_ob |

## RandomNumberGenerator
Inherits: `RefCounted`

Provides methods for generating pseudo-random numbers.

| Signature | Notes |
|---|---|
| `void rand_weighted(weights: PackedFloat32Array)` | Returns a random integer between [code]0[/code] and the size of the array that is passed as a parameter. Each value in the array should be a non-negative floating-point number that |
| `void randf()` | Returns a pseudo-random float between [code]0.0[/code] and [code]1.0[/code] (inclusive). |
| `void randf_range(from: float, to: float)` | Returns a pseudo-random float between [param from] and [param to] (inclusive). |
| `void randfn(mean: float = 0.0, deviation: float = 1.0)` | Returns a [url=https://en.wikipedia.org/wiki/Normal_distribution]normally-distributed[/url], pseudo-random floating-point number from the specified [param mean] and a standard [par |
| `void randi()` | Returns a pseudo-random 32-bit unsigned integer between [code]0[/code] and [code]4294967295[/code] (inclusive). |
| `void randi_range(from: int, to: int)` | Returns a pseudo-random 32-bit signed integer between [param from] and [param to] (inclusive). |
| `void randomize()` | Sets up a time-based seed for this [RandomNumberGenerator] instance. Unlike the [@GlobalScope] random number generation functions, different [RandomNumberGenerator] instances can u |

## Vector2

A 2D vector using floating-point coordinates.

| Signature | Notes |
|---|---|
| `void abs()` | Returns a new vector with all components in absolute values (i.e. positive). |
| `void angle()` | Returns this vector's angle with respect to the positive X axis, or [code](1, 0)[/code] vector, in radians. For example, [code]Vector2.RIGHT.angle()[/code] will return zero, [code] |
| `void angle_to(to: Vector2)` | Returns the signed angle to the given vector, in radians. The result ranges from [code]-PI[/code] to [code]PI[/code] (inclusive). [url=https://raw.githubusercontent.com/godotengine |
| `void angle_to_point(to: Vector2)` | Returns the signed angle between the X axis and the line from this vector to point [param to], in radians. The result ranges from [code]-PI[/code] to [code]PI[/code] (inclusive). [ |
| `void aspect()` | Returns this vector's aspect ratio, which is [member x] divided by [member y]. |
| `void bezier_derivative(control_1: Vector2, control_2: Vector2, end: Vector2, t: float)` | Returns the derivative at the given [param t] on the [url=https://en.wikipedia.org/wiki/B%C3%A9zier_curve]Bézier curve[/url] defined by this vector and the given [param control_1], |
| `void bezier_interpolate(control_1: Vector2, control_2: Vector2, end: Vector2, t: float)` | Returns the point at the given [param t] on the [url=https://en.wikipedia.org/wiki/B%C3%A9zier_curve]Bézier curve[/url] defined by this vector and the given [param control_1], [par |
| `void bounce(n: Vector2)` | Returns the vector "bounced off" from a line defined by the given normal [param n] perpendicular to the line. [b]Note:[/b] [method bounce] performs the operation that most engines  |
| `void ceil()` | Returns a new vector with all components rounded up (towards positive infinity). |
| `void clamp(min: Vector2, max: Vector2)` | Returns a new vector with all components clamped between the components of [param min] and [param max], by running [method @GlobalScope.clamp] on each component. |
| `void clampf(min: float, max: float)` | Returns a new vector with all components clamped between [param min] and [param max], by running [method @GlobalScope.clamp] on each component. |
| `void cross(with: Vector2)` | Returns the 2D analog of the cross product for this vector and [param with]. This is the signed area of the parallelogram formed by the two vectors. If the second vector is clockwi |
| `void cubic_interpolate(b: Vector2, pre_a: Vector2, post_b: Vector2, weight: float)` | Performs a cubic interpolation between this vector and [param b] using [param pre_a] and [param post_b] as handles, and returns the result at position [param weight]. [param weight |
| `void cubic_interpolate_in_time(b: Vector2, pre_a: Vector2, post_b: Vector2, weight: float, b_t: float, pre_a_t: float, post_b_t: float)` | Performs a cubic interpolation between this vector and [param b] using [param pre_a] and [param post_b] as handles, and returns the result at position [param weight]. [param weight |
| `void direction_to(to: Vector2)` | Returns the normalized vector pointing from this vector to [param to]. [code]a.direction_to(b)[/code] is equivalent to [code](b - a).normalized()[/code]. See also [method normalize |
| `void distance_squared_to(to: Vector2)` | Returns the squared [url=https://en.wikipedia.org/wiki/Euclidean_distance]Euclidean distance[/url] between this vector and [param to]. This method runs faster than [method distance |
| `void distance_to(to: Vector2)` | Returns the [url=https://en.wikipedia.org/wiki/Euclidean_distance]Euclidean distance[/url] between this vector and [param to]. |
| `void dot(with: Vector2)` | Returns the dot product of this vector and [param with]. This can be used to compare the angle between two vectors. For example, this can be used to determine whether an enemy is f |
| `void floor()` | Returns a new vector with all components rounded down (towards negative infinity). |
| `void from_angle(angle: float)` | Creates a [Vector2] rotated to the given [param angle] in radians. This is equivalent to doing [code]Vector2(cos(angle), sin(angle))[/code] or [code]Vector2.RIGHT.rotated(angle)[/c |
| `void inverse()` | Returns the inverse of the vector. This is the same as [code]Vector2(1.0 / v.x, 1.0 / v.y)[/code]. |
| `void is_equal_approx(to: Vector2)` | Returns [code]true[/code] if this vector and [param to] are approximately equal, by running [method @GlobalScope.is_equal_approx] on each component. |
| `void is_finite()` | Returns [code]true[/code] if this vector is finite, by calling [method @GlobalScope.is_finite] on each component. |
| `void is_normalized()` | Returns [code]true[/code] if the vector is normalized, i.e. its length is approximately equal to 1. |
| `void is_zero_approx()` | Returns [code]true[/code] if this vector's values are approximately zero, by running [method @GlobalScope.is_zero_approx] on each component. This method is faster than using [metho |
| `void length()` | Returns the length (magnitude) of this vector. |
| `void length_squared()` | Returns the squared length (squared magnitude) of this vector. This method runs faster than [method length], so prefer it if you need to compare vectors or need the squared distanc |
| `void lerp(to: Vector2, weight: float)` | Returns the result of the linear interpolation between this vector and [param to] by amount [param weight]. [param weight] is on the range of [code]0.0[/code] to [code]1.0[/code],  |
| `void limit_length(length: float = 1.0)` | Returns the vector with a maximum length by limiting its length to [param length]. If the vector is non-finite, the result is undefined. |
| `void max(with: Vector2)` | Returns the component-wise maximum of this and [param with], equivalent to [code]Vector2(maxf(x, with.x), maxf(y, with.y))[/code]. |
| `void max_axis_index()` | Returns the axis of the vector's highest value. See [code]AXIS_*[/code] constants. If all components are equal, this method returns [constant AXIS_X]. |
| `void maxf(with: float)` | Returns the component-wise maximum of this and [param with], equivalent to [code]Vector2(maxf(x, with), maxf(y, with))[/code]. |
| `void min(with: Vector2)` | Returns the component-wise minimum of this and [param with], equivalent to [code]Vector2(minf(x, with.x), minf(y, with.y))[/code]. |
| `void min_axis_index()` | Returns the axis of the vector's lowest value. See [code]AXIS_*[/code] constants. If all components are equal, this method returns [constant AXIS_Y]. |
| `void minf(with: float)` | Returns the component-wise minimum of this and [param with], equivalent to [code]Vector2(minf(x, with), minf(y, with))[/code]. |
| `void move_toward(to: Vector2, delta: float)` | Returns a new vector moved toward [param to] by the fixed [param delta] amount. Will not go past the final value. |
| `void normalized()` | Returns the result of scaling the vector to unit length. Equivalent to [code]v / v.length()[/code]. Returns [code](0, 0)[/code] if [code]v.length() == 0[/code]. See also [method is |
| `void orthogonal()` | Returns a perpendicular vector rotated 90 degrees counter-clockwise compared to the original, with the same length. |
| `void posmod(mod: float)` | Returns a vector composed of the [method @GlobalScope.fposmod] of this vector's components and [param mod]. |
| `void posmodv(modv: Vector2)` | Returns a vector composed of the [method @GlobalScope.fposmod] of this vector's components and [param modv]'s components. |
| `void project(b: Vector2)` | Returns a new vector resulting from projecting this vector onto the given vector [param b]. The resulting new vector is parallel to [param b]. See also [method slide]. [b]Note:[/b] |
| `void reflect(line: Vector2)` | Returns the result of reflecting the vector from a line defined by the given direction vector [param line]. [b]Note:[/b] [method reflect] differs from what other engines and framew |
| `void rotated(angle: float)` | Returns the result of rotating this vector by [param angle] (in radians). See also [method @GlobalScope.deg_to_rad]. |
| `void round()` | Returns a new vector with all components rounded to the nearest integer, with halfway cases rounded away from zero. |
| `void sign()` | Returns a new vector with each component set to [code]1.0[/code] if it's positive, [code]-1.0[/code] if it's negative, and [code]0.0[/code] if it's zero. The result is identical to |
| `void slerp(to: Vector2, weight: float)` | Returns the result of spherical linear interpolation between this vector and [param to], by amount [param weight]. [param weight] is on the range of 0.0 to 1.0, representing the am |
| `void slide(n: Vector2)` | Returns a new vector resulting from sliding this vector along a line with normal [param n]. The resulting new vector is perpendicular to [param n], and is equivalent to this vector |
| `void snapped(step: Vector2)` | Returns a new vector with each component snapped to the nearest multiple of the corresponding component in [param step]. This can also be used to round the components to an arbitra |
| `void snappedf(step: float)` | Returns a new vector with each component snapped to the nearest multiple of [param step]. This can also be used to round the components to an arbitrary number of decimals. |

## Vector3

A 3D vector using floating-point coordinates.

| Signature | Notes |
|---|---|
| `void abs()` | Returns a new vector with all components in absolute values (i.e. positive). |
| `void angle_to(to: Vector3)` | Returns the unsigned minimum angle to the given vector, in radians. |
| `void bezier_derivative(control_1: Vector3, control_2: Vector3, end: Vector3, t: float)` | Returns the derivative at the given [param t] on the [url=https://en.wikipedia.org/wiki/B%C3%A9zier_curve]Bézier curve[/url] defined by this vector and the given [param control_1], |
| `void bezier_interpolate(control_1: Vector3, control_2: Vector3, end: Vector3, t: float)` | Returns the point at the given [param t] on the [url=https://en.wikipedia.org/wiki/B%C3%A9zier_curve]Bézier curve[/url] defined by this vector and the given [param control_1], [par |
| `void bounce(n: Vector3)` | Returns the vector "bounced off" from a plane defined by the given normal [param n]. [b]Note:[/b] [method bounce] performs the operation that most engines and frameworks call [code |
| `void ceil()` | Returns a new vector with all components rounded up (towards positive infinity). |
| `void clamp(min: Vector3, max: Vector3)` | Returns a new vector with all components clamped between the components of [param min] and [param max], by running [method @GlobalScope.clamp] on each component. |
| `void clampf(min: float, max: float)` | Returns a new vector with all components clamped between [param min] and [param max], by running [method @GlobalScope.clamp] on each component. |
| `void cross(with: Vector3)` | Returns the cross product of this vector and [param with]. This returns a vector perpendicular to both this and [param with], which would be the normal vector of the plane defined  |
| `void cubic_interpolate(b: Vector3, pre_a: Vector3, post_b: Vector3, weight: float)` | Performs a cubic interpolation between this vector and [param b] using [param pre_a] and [param post_b] as handles, and returns the result at position [param weight]. [param weight |
| `void cubic_interpolate_in_time(b: Vector3, pre_a: Vector3, post_b: Vector3, weight: float, b_t: float, pre_a_t: float, post_b_t: float)` | Performs a cubic interpolation between this vector and [param b] using [param pre_a] and [param post_b] as handles, and returns the result at position [param weight]. [param weight |
| `void direction_to(to: Vector3)` | Returns the normalized vector pointing from this vector to [param to]. [code]a.direction_to(b)[/code] is equivalent to [code](b - a).normalized()[/code]. See also [method normalize |
| `void distance_squared_to(to: Vector3)` | Returns the squared [url=https://en.wikipedia.org/wiki/Euclidean_distance]Euclidean distance[/url] between this vector and [param to]. This method runs faster than [method distance |
| `void distance_to(to: Vector3)` | Returns the [url=https://en.wikipedia.org/wiki/Euclidean_distance]Euclidean distance[/url] between this vector and [param to]. |
| `void dot(with: Vector3)` | Returns the dot product of this vector and [param with]. This can be used to compare the angle between two vectors. For example, this can be used to determine whether an enemy is f |
| `void floor()` | Returns a new vector with all components rounded down (towards negative infinity). |
| `void inverse()` | Returns the inverse of the vector. This is the same as [code]Vector3(1.0 / v.x, 1.0 / v.y, 1.0 / v.z)[/code]. |
| `void is_equal_approx(to: Vector3)` | Returns [code]true[/code] if this vector and [param to] are approximately equal, by running [method @GlobalScope.is_equal_approx] on each component. |
| `void is_finite()` | Returns [code]true[/code] if this vector is finite, by calling [method @GlobalScope.is_finite] on each component. |
| `void is_normalized()` | Returns [code]true[/code] if the vector is normalized, i.e. its length is approximately equal to 1. |
| `void is_zero_approx()` | Returns [code]true[/code] if this vector's values are approximately zero, by running [method @GlobalScope.is_zero_approx] on each component. This method is faster than using [metho |
| `void length()` | Returns the length (magnitude) of this vector. |
| `void length_squared()` | Returns the squared length (squared magnitude) of this vector. This method runs faster than [method length], so prefer it if you need to compare vectors or need the squared distanc |
| `void lerp(to: Vector3, weight: float)` | Returns the result of the linear interpolation between this vector and [param to] by amount [param weight]. [param weight] is on the range of [code]0.0[/code] to [code]1.0[/code],  |
| `void limit_length(length: float = 1.0)` | Returns the vector with a maximum length by limiting its length to [param length]. If the vector is non-finite, the result is undefined. |
| `void max(with: Vector3)` | Returns the component-wise maximum of this and [param with], equivalent to [code]Vector3(maxf(x, with.x), maxf(y, with.y), maxf(z, with.z))[/code]. |
| `void max_axis_index()` | Returns the axis of the vector's highest value. See [code]AXIS_*[/code] constants. If all components are equal, this method returns [constant AXIS_X]. |
| `void maxf(with: float)` | Returns the component-wise maximum of this and [param with], equivalent to [code]Vector3(maxf(x, with), maxf(y, with), maxf(z, with))[/code]. |
| `void min(with: Vector3)` | Returns the component-wise minimum of this and [param with], equivalent to [code]Vector3(minf(x, with.x), minf(y, with.y), minf(z, with.z))[/code]. |
| `void min_axis_index()` | Returns the axis of the vector's lowest value. See [code]AXIS_*[/code] constants. If all components are equal, this method returns [constant AXIS_Z]. |
| `void minf(with: float)` | Returns the component-wise minimum of this and [param with], equivalent to [code]Vector3(minf(x, with), minf(y, with), minf(z, with))[/code]. |
| `void move_toward(to: Vector3, delta: float)` | Returns a new vector moved toward [param to] by the fixed [param delta] amount. Will not go past the final value. |
| `void normalized()` | Returns the result of scaling the vector to unit length. Equivalent to [code]v / v.length()[/code]. Returns [code](0, 0, 0)[/code] if [code]v.length() == 0[/code]. See also [method |
| `void octahedron_decode(uv: Vector2)` | Returns the [Vector3] from an octahedral-compressed form created using [method octahedron_encode] (stored as a [Vector2]). |
| `void octahedron_encode()` | Returns the octahedral-encoded (oct32) form of this [Vector3] as a [Vector2]. Since a [Vector2] occupies 1/3 less memory compared to [Vector3], this form of compression can be used |
| `void outer(with: Vector3)` | Returns the outer product with [param with]. |
| `void posmod(mod: float)` | Returns a vector composed of the [method @GlobalScope.fposmod] of this vector's components and [param mod]. |
| `void posmodv(modv: Vector3)` | Returns a vector composed of the [method @GlobalScope.fposmod] of this vector's components and [param modv]'s components. |
| `void project(b: Vector3)` | Returns a new vector resulting from projecting this vector onto the given vector [param b]. The resulting new vector is parallel to [param b]. See also [method slide]. [b]Note:[/b] |
| `void reflect(n: Vector3)` | Returns the result of reflecting the vector through a plane defined by the given normal vector [param n]. [b]Note:[/b] [method reflect] differs from what other engines and framewor |
| `void rotated(axis: Vector3, angle: float)` | Returns the result of rotating this vector around a given axis by [param angle] (in radians). The axis must be a normalized vector. See also [method @GlobalScope.deg_to_rad]. |
| `void round()` | Returns a new vector with all components rounded to the nearest integer, with halfway cases rounded away from zero. |
| `void sign()` | Returns a new vector with each component set to [code]1.0[/code] if it's positive, [code]-1.0[/code] if it's negative, and [code]0.0[/code] if it's zero. The result is identical to |
| `void signed_angle_to(to: Vector3, axis: Vector3)` | Returns the signed angle to the given vector, in radians. The sign of the angle is positive in a counter-clockwise direction and negative in a clockwise direction when viewed from  |
| `void slerp(to: Vector3, weight: float)` | Returns the result of spherical linear interpolation between this vector and [param to], by amount [param weight]. [param weight] is on the range of 0.0 to 1.0, representing the am |
| `void slide(n: Vector3)` | Returns a new vector resulting from sliding this vector along a plane with normal [param n]. The resulting new vector is perpendicular to [param n], and is equivalent to this vecto |
| `void snapped(step: Vector3)` | Returns a new vector with each component snapped to the nearest multiple of the corresponding component in [param step]. This can also be used to round the components to an arbitra |
| `void snappedf(step: float)` | Returns a new vector with each component snapped to the nearest multiple of [param step]. This can also be used to round the components to an arbitrary number of decimals. |

## Rect2

A 2D axis-aligned bounding box using floating-point coordinates.

| Signature | Notes |
|---|---|
| `void abs()` | Returns a [Rect2] equivalent to this rectangle, with its width and height modified to be non-negative values, and with its [member position] being the top-left corner of the rectan |
| `void encloses(b: Rect2)` | Returns [code]true[/code] if this rectangle [i]completely[/i] encloses the [param b] rectangle. |
| `void expand(to: Vector2)` | Returns a copy of this rectangle expanded to align the edges with the given [param to] point, if necessary. [codeblocks] [gdscript] var rect = Rect2(0, 0, 5, 2) rect = rect.expand( |
| `void get_area()` | Returns the rectangle's area. This is equivalent to [code]size.x * size.y[/code]. See also [method has_area]. |
| `void get_center()` | Returns the center point of the rectangle. This is the same as [code]position + (size / 2.0)[/code]. |
| `void get_support(direction: Vector2)` | Returns the vertex's position of this rect that's the farthest in the given direction. This point is commonly known as the support point in collision detection algorithms. |
| `void grow(amount: float)` | Returns a copy of this rectangle extended on all sides by the given [param amount]. A negative [param amount] shrinks the rectangle instead. See also [method grow_individual] and [ |
| `void grow_individual(left: float, top: float, right: float, bottom: float)` | Returns a copy of this rectangle with its [param left], [param top], [param right], and [param bottom] sides extended by the given amounts. Negative values shrink the sides, instea |
| `void grow_side(side: int, amount: float)` | Returns a copy of this rectangle with its [param side] extended by the given [param amount] (see [enum Side] constants). A negative [param amount] shrinks the rectangle, instead. S |
| `void has_area()` | Returns [code]true[/code] if this rectangle has positive width and height. See also [method get_area]. |
| `void has_point(point: Vector2)` | Returns [code]true[/code] if the rectangle contains the given [param point]. By convention, points on the right and bottom edges are [b]not[/b] included. [b]Note:[/b] This method i |
| `void intersection(b: Rect2)` | Returns the intersection between this rectangle and [param b]. If the rectangles do not intersect, returns an empty [Rect2]. [codeblocks] [gdscript] var rect1 = Rect2(0, 0, 5, 10)  |
| `void intersects(b: Rect2, include_borders: bool = false)` | Returns [code]true[/code] if this rectangle overlaps with the [param b] rectangle. The edges of both rectangles are excluded, unless [param include_borders] is [code]true[/code]. |
| `void is_equal_approx(rect: Rect2)` | Returns [code]true[/code] if this rectangle and [param rect] are approximately equal, by calling [method Vector2.is_equal_approx] on the [member position] and the [member size]. |
| `void is_finite()` | Returns [code]true[/code] if this rectangle's values are finite, by calling [method Vector2.is_finite] on the [member position] and the [member size]. |
| `void merge(b: Rect2)` | Returns a [Rect2] that encloses both this rectangle and [param b] around the edges. See also [method encloses]. |

## Color

A color represented in RGBA format.

| Signature | Notes |
|---|---|
| `void blend(over: Color)` | Returns a new color resulting from overlaying this color over the given color. In a painting program, you can imagine it as the [param over] color painted over this color (includin |
| `void clamp(min: Color = Color(0, 0, 0, 0), max: Color = Color(1, 1, 1, 1))` | Returns a new color with all components clamped between the components of [param min] and [param max], by running [method @GlobalScope.clamp] on each component. |
| `void darkened(amount: float)` | Returns a new color resulting from making this color darker by the specified [param amount] (ratio from 0.0 to 1.0). See also [method lightened]. [codeblocks] [gdscript] var green  |
| `void from_hsv(h: float, s: float, v: float, alpha: float = 1.0)` | Constructs a color from an [url=https://en.wikipedia.org/wiki/HSL_and_HSV]HSV profile[/url]. The hue ([param h]), saturation ([param s]), and value ([param v]) are typically betwee |
| `void from_ok_hsl(h: float, s: float, l: float, alpha: float = 1.0)` | Constructs a color from an [url=https://bottosson.github.io/posts/colorpicker/]OK HSL profile[/url]. The hue ([param h]), saturation ([param s]), and lightness ([param l]) are typi |
| `void from_rgba8(r8: int, g8: int, b8: int, a8: int = 255)` | Returns a [Color] constructed from red ([param r8]), green ([param g8]), blue ([param b8]), and optionally alpha ([param a8]) integer channels, each divided by [code]255.0[/code] f |
| `void from_rgbe9995(rgbe: int)` | Decodes a [Color] from an RGBE9995 format integer. See [constant Image.FORMAT_RGBE9995]. |
| `void from_string(str: String, default: Color)` | Creates a [Color] from the given string, which can be either an HTML color code or a named color (case-insensitive). Returns [param default] if the color cannot be inferred from th |
| `void get_luminance()` | Returns the light intensity of the color, as a value between 0.0 and 1.0 (inclusive). This is useful when determining light or dark color. Colors with a luminance smaller than 0.5  |
| `void hex(hex: int)` | Returns the [Color] associated with the provided [param hex] integer in 32-bit RGBA format (8 bits per channel). This method is the inverse of [method to_rgba32]. In GDScript and C |
| `void hex64(hex: int)` | Returns the [Color] associated with the provided [param hex] integer in 64-bit RGBA format (16 bits per channel). This method is the inverse of [method to_rgba64]. In GDScript and  |
| `void html(rgba: String)` | Returns a new color from [param rgba], an HTML hexadecimal color string. [param rgba] is not case-sensitive, and may be prefixed by a hash sign ([code]#[/code]). [param rgba] must  |
| `void html_is_valid(color: String)` | Returns [code]true[/code] if [param color] is a valid HTML hexadecimal color string. The string must be a hexadecimal value (case-insensitive) of either 3, 4, 6 or 8 digits, and ma |
| `void inverted()` | Returns the color with its [member r], [member g], and [member b] components inverted ([code](1 - r, 1 - g, 1 - b, a)[/code]). [codeblocks] [gdscript] var black = Color.WHITE.inver |
| `void is_equal_approx(to: Color)` | Returns [code]true[/code] if this color and [param to] are approximately equal, by running [method @GlobalScope.is_equal_approx] on each component. |
| `void lerp(to: Color, weight: float)` | Returns the linear interpolation between this color's components and [param to]'s components. The interpolation factor [param weight] should be between 0.0 and 1.0 (inclusive). See |
| `void lightened(amount: float)` | Returns a new color resulting from making this color lighter by the specified [param amount], which should be a ratio from 0.0 to 1.0. See also [method darkened]. [codeblocks] [gds |
| `void linear_to_srgb()` | Returns a copy of the color that is encoded using the [url=https://en.wikipedia.org/wiki/SRGB]nonlinear sRGB transfer function[/url]. This method requires the original color to use |
| `void srgb_to_linear()` | Returns a copy of the color that uses linear encoding. This method requires the original color to be encoded using the [url=https://en.wikipedia.org/wiki/SRGB]nonlinear sRGB transf |
| `void to_abgr32()` | Returns the color converted to a 32-bit integer in ABGR format (each component is 8 bits). ABGR is the reversed version of the default RGBA format. [codeblocks] [gdscript] var colo |
| `void to_abgr64()` | Returns the color converted to a 64-bit integer in ABGR format (each component is 16 bits). ABGR is the reversed version of the default RGBA format. [codeblocks] [gdscript] var col |
| `void to_argb32()` | Returns the color converted to a 32-bit integer in ARGB format (each component is 8 bits). ARGB is more compatible with DirectX. [codeblocks] [gdscript] var color = Color(1, 0.5, 0 |
| `void to_argb64()` | Returns the color converted to a 64-bit integer in ARGB format (each component is 16 bits). ARGB is more compatible with DirectX. [codeblocks] [gdscript] var color = Color(1, 0.5,  |
| `void to_html(with_alpha: bool = true)` | Returns the color converted to an HTML hexadecimal color [String] in RGBA format, without the hash ([code]#[/code]) prefix. Setting [param with_alpha] to [code]false[/code], exclud |
| `void to_rgba32()` | Returns the color converted to a 32-bit integer in RGBA format (each component is 8 bits). RGBA is Godot's default format. This method is the inverse of [method hex]. [codeblocks]  |
| `void to_rgba64()` | Returns the color converted to a 64-bit integer in RGBA format (each component is 16 bits). RGBA is Godot's default format. This method is the inverse of [method hex64]. [codeblock |
