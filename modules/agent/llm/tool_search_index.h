/**************************************************************************/
/*  tool_search_index.h                                                   */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"

namespace agent {

struct ToolSearchHit {
	String name;
	String summary;
	String capability;
	Array params;
	double score = 0.0;
	int order = 0;
};

// Ranked keyword search over the tool registry (B2).
//
// Build once per tool-surface signature from `AgentHost::list_tools_for_session`
// dictionaries, then answer `tool_search` queries: weighted BM25 over name (3.0),
// capability (2.0), summary (1.5) and parameter text (1.0), with a family-match
// tier that lists an entire `family.*` in registry order for one-word family
// queries ("engine", "audio"). No I/O, no engine singletons: main thread only.
class ToolSearchIndex {
public:
	void build(const Array &p_defs);

	// Returns every matching document sorted by (family_match, score desc,
	// registry order asc). Empty query returns all documents in registry order.
	void search(const String &p_query, Vector<ToolSearchHit> &r_hits) const;

	int size() const { return docs.size(); }

	static void tokenize(const String &p_text, Vector<String> &r_tokens);

private:
	struct Doc {
		String name;
		String summary;
		String capability;
		String family;
		Array params;
		int order = 0;
		int length = 0;
		HashMap<String, double> tf;
	};

	Vector<Doc> docs;
	HashMap<String, Vector<int>> postings;
	HashMap<String, double> idf;
	double avg_length = 1.0;
};

} // namespace agent
