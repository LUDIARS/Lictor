export default {
  post: (
    result: string | null,
    plain: string,
    previous: string | null,
  ): true | string | undefined => {
    const latest = [...plain.matchAll(
      /New MCP server found in|\? for shortcuts|\(shift\+tab to cycle\)/gu,
    )].at(-1);
    const trustOption = plain.lastIndexOf("Yes, I trust this folder");
    const trustHeading = plain.indexOf("Quick safety check:");
    if (trustHeading >= 0 && trustOption > trustHeading && trustOption > (latest?.index ?? -1)) {
      return result === "workspace-trust" ? true : "trust dialog was not held";
    }
    if (latest?.[0] === "New MCP server found in") {
      return result === "mcp-server-approval" ? true : "MCP dialog was not held";
    }
    if (previous === null) return undefined;
    const expected = latest === undefined ? previous : null;
    return result === expected ? true : "dialog state changed without composer evidence";
  },
};
