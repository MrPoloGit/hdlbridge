entity e is
  generic (
    WIDTH : integer := 8;
    DEPTH : natural
  );
  port (x : in std_logic_vector(WIDTH - 1 downto 0));
end e;
