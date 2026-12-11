entity e is
  port (c : in boolean;
        y : out std_logic);
end e;
architecture rtl of e is
  signal s : string(1 to 2);

  function sel_string_f(c : boolean; t, f : string) return string is
  begin
    if c then
      return t;
    else
      return f;
    end if;
  end function sel_string_f;
begin
  s <= sel_string_f(c, "ab", "cd");
  y <= '1';
end rtl;
